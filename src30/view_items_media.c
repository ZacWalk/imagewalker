// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Items view media hosting, transport controls, auto-advance, repeat and slideshow,
// background metadata and verbose-metadata loading, comparison equality, selection-stack
// properties and text selection, retro routing (C64, SID, tracker, text/hex), and pointer,
// keyboard, wheel, touch gesture, drag-and-drop, and context-menu handling.
// These behaviors carry forward ImageCanvasMedia.cpp, ImageCanvasProperties.cpp, ImageCanvasRetro.cpp and
// ImageCanvasInput.cpp.

#include "view_items.h"
#include "view_items_internal.h"

#include "app.h"
#include "app_colors.h"
#include "app_commands.h"
#include "app_internal.h"
#include "app_settings.h"
#include "app_text.h"
#include "app_theme.h"
#include "av_player.h"
#include "av_sid.h"
#include "av_tracker.h"
#include "av_visualizer.h"
#include "files.h"
#include "iw3_async.h"
#include "lib64/host/session.h"
#include "lib64/listing.h"
#include "lib64/roms.h"
#include "libdesktop/draw/list.h"
#include "libdesktop/draw/text.h"
#include "libdesktop/platform/clipboard.h"
#include "libdesktop/platform/shell.h"
#include "libdesktop/platform/window.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/launch.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/time.h"
#include "libdesktop/text/buffer.h"
#include "libdesktop/text/strings.h"
#include "libdesktop/text/utf.h"
#include <zlib.h>
#include "libdesktop/ui/bind.h"
#include "libdesktop/ui/theme.h"
#include "metadata.h"
#include "model.h"
#include "model_display.h"
#include "model_document.h"
#include "model_property.h"
#include "ui_c64.h"
#include "ui_document.h"
#include "ui_controllers.h"
#include "ui_elements.h"
#include "ui_music.h"
#include "ui_sid.h"
#include "ui_tracker.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* ---- Internal types & module state --------------------------------------------------------------------------- */

enum
{
	IW3_DEFAULT_SEEK_STEP_SEC = 5,
	IW3_SLIDESHOW_DELAY_SEC = 3,
	IW3_COMPARE_METADATA_LIMIT = 64
};

typedef struct iw3_cached_metadata
{
	dd_string path; /* interned */
	iw3_item_metadata md;
	uint64_t last_used;
} iw3_cached_metadata;

typedef struct iw3_cached_verbose
{
	dd_string path; /* interned */
	iw3_verbose_info info;
	uint64_t last_used;
} iw3_cached_verbose;

typedef struct iw3_metadata_job
{
	uint64_t generation;
	iw3_array paths;  /* dd_string (interned) */
	iw3_array values; /* iw3_item_metadata */
	size_t offset;
	bool aggregate;
	size_t selection_count;
} iw3_metadata_job;

typedef struct iw3_verbose_job
{
	uint64_t generation;
	dd_string path; /* interned */
	iw3_verbose_info info;
} iw3_verbose_job;

typedef struct iw3_verbose_row
{
	uint64_t key;
	dd_string title;
	dd_string text;
	dd_view_u8 bytes;
	uint32_t hex_lines;
	ld_size picture_size;
	draw_texture_ref texture;
	const iw3_image* image;
	uint32_t depth;
	uint8_t ui_state;
} iw3_verbose_row;

typedef struct iw3_equality_job
{
	uint64_t generation;
	dd_string first;  /* interned */
	dd_string second; /* interned */
	bool identical;
} iw3_equality_job;

typedef struct iw3_bitmap_caption
{
	draw_texture_ref texture;
	iw3_rectd bounds;
} iw3_bitmap_caption;

typedef struct iw3_items_media_state
{
	iw3_av_player* player;
	int32_t shown_state;
	draw_texture_ref video_tex;
	uint32_t video_tex_gen;
	dd_string video_source; /* interned */

	/* Input & gesture state */
	bool suppress_context_menu;
	bool selecting_zoom;
	ld_pointf zoom_sel_start;
	ld_pointf zoom_sel_cur;
	bool panning_image;
	ld_pointf image_drag_origin;
	ld_pointf image_drag_point;
	bool dragging_other_shown;
	ld_pointf other_shown_drag_start;
	bool dragging_compare_scrubber;
	double pinch_distance;
	uint64_t gesture_zoom_distance;
	double gesture_zoom_start;
	ld_pointf gesture_pan_point;
	uint32_t last_cursor;

	/* Text selection & link state */
	bool text_focused;
	dd_string desc_url; /* interned */

	/* Retro & audio monitor state */
	iw3_retro_preview retro_kind;
	dd_string retro_path; /* interned */
	iw3_sid_monitor_state sid_monitor;
	iw3_tracker_monitor_state tracker_monitor;
	iw3_c64_disk_state c64_disk;
	iw3_c64_cartridge_state c64_cart;
	iw3_c64_screen_state c64_screen;
	bool c64_is_cart;
	bool c64_disk_init;
	ld_rect c64_monitor_bounds;
	iw3_av_visualizer_frame spectrum;
	dd_string spectrum_source; /* interned */
	iw3_array caption_bitmaps;
	uint64_t caption_key;
	bool monitors_init;
	bool expand_pressed;
	draw_texture_ref c64_tex;
	uint64_t c64_frame;
	iw3_array doc_bytes; /* uint8_t */
	iw3_document_text decoded;
	iw3_csv_preview csv;
	iw3_array zip_directory;
	iw3_archive_browser browser;
	iw3_array entries;
	bool inside_zip;
	ui_scroll_point directory_offset;
	bool wrap;
	txt_buffer* doc_buf;
	uint32_t doc_gen;
	bool doc_is_text;
	bool doc_is_hex;

	/* Metadata & verbose caches */
	iw3_array metadata_cache; /* iw3_cached_metadata */
	iw3_array verbose_cache;  /* iw3_cached_verbose */
	dd_arena verbose_titles;
	const void* verbose_blocks;
	const void* verbose_streams;
	dd_string verbose_path;
	uint64_t cache_clock;
	uint64_t compare_equality_gen;
	iw3_display_comparison comparison;
	iw3_view_menu context_menu;
} iw3_items_media_state;

static iw3_items_media_state s_media;
static const iw3_av_visualizer_frame quiet_spectrum = {0};

/* ---- Forward declarations ------------------------------------------------------------------------------------ */

static void follow_playback(iw3_view_state* s);
static void continue_sequence(iw3_view_state* s, iw3_sequence_end end);
static void show_slide(iw3_view_state* s, size_t index);
static const iw3_item_metadata* cached_metadata(dd_string path);
static const iw3_verbose_info* cached_verbose(dd_string path);
static void queue_verbose_metadata(iw3_view_state* s, dd_string path);
static void queue_compare_equality(iw3_view_state* s);
static void queue_metadata(iw3_view_state* s, iw3_array paths, bool aggregate, size_t selection_count);
static iw3_display_state* current_display(iw3_view_state* s);
static void free_c64_tex(void);
static void sync_display_retro(iw3_view_state* s);
static void sync_transport(iw3_view_state* s, bool sync_visibility);
static void clear_bitmap_captions(void);

/* ---- Small helpers ------------------------------------------------------------------------------------------- */

static bool is_media_kind(iw3_item_kind kind)
{
	return kind == IW3_ITEM_VIDEO || kind == IW3_ITEM_AUDIO;
}

static bool is_viewable_kind(iw3_item_kind kind)
{
	return kind == IW3_ITEM_IMAGE || is_media_kind(kind);
}

static float volume_of_options(const iw3_playback_options* opt)
{
	return (float)opt->volume / 100.0f;
}

static void format_mm_ss(int64_t ticks, dd_slice_u8 out)
{
	const int64_t total_sec = ticks > 0 ? ticks / IW3_TICKS_PER_SECOND : 0;
	const int64_t mins = total_sec / 60;
	const int64_t secs = total_sec % 60;
	char buf[32];
	const int n = snprintf(buf, sizeof buf, "%" PRId64 ":%02" PRId64, mins, secs);
	if (n > 0)
	{
		(void)iw3_text_copy(out, (dd_string){(const uint8_t*)buf, (size_t)n});
	}
	else if (out.len > 0)
	{
		out.p[0] = 0;
	}
}

static void set_window_cursor(uint32_t cursor)
{
	if (s_media.last_cursor == cursor)
	{
		return;
	}
	s_media.last_cursor = cursor;
	ui_window* w = iw3_frame_window();
	if (w != NULL)
	{
		(void)pf_window_set_cursor(ui_window_key(w), (pf_cursor)cursor);
	}
}

static dd_string find_first_url(dd_string text)
{
	if (text.p == NULL || text.len < 8)
	{
		return (dd_string){NULL, 0};
	}
	for (size_t i = 0; i + 8 <= text.len; ++i)
	{
		const bool is_http = (i + 7 <= text.len && memcmp(text.p + i, "http://", 7) == 0) ||
		                     (i + 8 <= text.len && memcmp(text.p + i, "https://", 8) == 0);
		if (is_http)
		{
			size_t end = i;
			while (end < text.len)
			{
				const uint8_t ch = text.p[end];
				if (ch <= ' ' || ch == '"' || ch == '<' || ch == '>' || ch == ')')
				{
					break;
				}
				++end;
			}
			return (dd_string){text.p + i, end - i};
		}
	}
	return (dd_string){NULL, 0};
}

static iw3_folder_item item_to_folder_item(const iw3_item* it)
{
	iw3_folder_item fi;
	memset(&fi, 0, sizeof fi);
	if (it == NULL)
	{
		return fi;
	}
	fi.path = it->path;
	fi.kind = it->kind;
	fi.size = it->size;
	fi.modified = it->modified;
	fi.width = (int32_t)it->width;
	fi.height = (int32_t)it->height;
	fi.has_size = (it->flags & IW3_ITEM_HAS_SIZE) != 0;
	fi.has_modified = (it->flags & IW3_ITEM_HAS_MODIFIED) != 0;
	fi.duration = it->duration_ms * 10000;
	fi.has_duration = (it->flags & IW3_ITEM_HAS_DURATION) != 0;
	return fi;
}

/* ---- Media hosting & transport (ImageCanvasMedia.cpp) -------------------------------------------------------- */

static void player_host_invalidate(void* ctx, uint32_t invalid)
{
	(void)ctx;
	iw3_frame_invalidate_view(invalid);
}

static dd_status player_host_queue_ui(void* ctx, const iw3_disposable_task* task, dd_view_u8 payload)
{
	(void)ctx;
	return iw3_ui_post_disposable(task, payload);
}

static void clear_video_frame(iw3_view_items_state* st)
{
	const bool had_frame = s_media.video_tex.generation != 0;
	draw_textures* textures = iw3_items_textures();
	if (had_frame && textures != NULL)
	{
		draw_textures_remove(textures, s_media.video_tex);
	}
	s_media.video_tex = (draw_texture_ref){0};
	s_media.video_tex_gen = 0;
	s_media.video_source = iw3_string_empty();
	st->block.media_video.texture = (draw_texture_ref){0};
	st->block.media_video.size = (ld_size){0};
	st->block.fullscreen_video.texture = (draw_texture_ref){0};
	st->block.fullscreen_video.size = (ld_size){0};
	if (had_frame)
	{
		ui_update(&st->block.view, ID_MEDIA_VIDEO);
		ui_update(&st->block.view, ID_FULLSCREEN_VIDEO);
		iw3_items_note_media_presentation(NULL);
	}
	st->block.media_video.pending = 1;
	st->block.fullscreen_video.pending = 1;
}

static void set_spectrum(dd_string source, const iw3_av_visualizer_frame* frame)
{
	s_media.spectrum_source = source;
	if (memcmp(frame->data, s_media.spectrum.data, sizeof frame->data) != 0)
	{
		s_media.spectrum = *frame;
		iw3_view_items_state* const st = iw3_items_state();
		if (!st->audio_details && st->block.media_switch.shown == 4u && ui_view_shown(&st->block.view))
		{
			ui_changed(&st->block.view, ID_MEDIA_MONITOR, 0);
		}
	}
}

static void on_player_status(void* ctx, const iw3_playback_status* status)
{
	(void)ctx;
	iw3_view_items_state* st = iw3_items_state();
	if (status == NULL)
	{
		return;
	}
	if (status->state == IW3_PLAYBACK_OPENING || status->state == IW3_PLAYBACK_ERROR)
	{
		st->block.fullscreen_scrubber.dragging = 0;
		if (st->block.view.window != NULL && st->block.view.capture == ID_FULLSCREEN_SCRUBBER)
		{
			const ui_input lost = {.kind = UI_IN_CAPTURE_LOST};
			(void)ui_window_input(st->block.view.window, &lost);
		}
		st->shown_subtitle[0] = '\0';
		clear_bitmap_captions();
		set_spectrum(iw3_string_empty(), &quiet_spectrum);
		clear_video_frame(st);
	}
	if (status->audio_output[0] != '\0')
	{
		(void)iw3_text_copy(dd_slice_of(st->played_output, sizeof st->played_output),
		                    iw3_text_of(dd_view_of(status->audio_output, sizeof status->audio_output)));
	}
	const bool state_changed = (int32_t)status->state != s_media.shown_state;
	sync_transport(st->view_state, state_changed);
	if (state_changed)
	{
		s_media.shown_state = (int32_t)status->state;
		if (iw3_retro_is_rendered(st->displayed_path) && status->state != IW3_PLAYBACK_OPENING)
		{
			sync_display_retro(st->view_state);
			iw3_items_rebuild_selection_stack(st->view_state);
			iw3_items_rebuild_layout(st->view_state);
		}
		if (ui_view_shown(&st->block.view))
		{
			ui_update(&st->block.view, ID_MEDIA_VIDEO);
			ui_update(&st->block.view, ID_FULLSCREEN_VIDEO);
			ui_update(&st->block.view, ID_MEDIA_MONITOR);
		}
	}
	else if (iw3_retro_is_rendered(st->displayed_path))
	{
		sync_display_retro(st->view_state);
	}
}

static void on_player_picture(void* ctx, const iw3_image* picture, uint32_t generation)
{
	(void)ctx;
	iw3_items_publish_video_frame(iw3_av_player_path(s_media.player), picture, generation);
}

void iw3_items_publish_video_frame(dd_string source, const iw3_image* picture, uint32_t generation)
{
	iw3_view_items_state* st = iw3_items_state();
	if (picture == NULL || !iw3_items_media_preview(st) || !iw3_text_ieq(st->displayed_path, source) ||
	    (generation == s_media.video_tex_gen && iw3_text_ieq(s_media.video_source, source)))
	{
		return;
	}
	const dd_status result = iw3_items_put_video_frame(&s_media.video_tex, picture);
	if (result != DD_OK)
	{
		iw3_log(iw3_cs("video texture"), dd_status_name(result));
	}
	const bool ready = result == DD_OK;
	s_media.video_tex_gen = generation;
	s_media.video_source = st->displayed_path;
	st->block.media_video.texture = s_media.video_tex;
	st->block.media_video.overlay = true;
	st->block.media_video.size = ready ? (ld_size){picture->pixels.width, picture->pixels.height} : (ld_size){0};
	st->block.media_video.pending = !ready;
	st->block.fullscreen_video.texture = st->block.media_video.texture;
	st->block.fullscreen_video.overlay = true;
	st->block.fullscreen_video.size = st->block.media_video.size;
	st->block.fullscreen_video.pending = st->block.media_video.pending;
	ui_update(&st->block.view, ID_MEDIA_VIDEO);
	ui_update(&st->block.view, ID_FULLSCREEN_VIDEO);
	iw3_items_note_media_presentation(picture);
}

const ui_picture_state* iw3_view_items_presented_video(const iw3_view_state* s)
{
	const iw3_view_items_state* st = iw3_items_state();
	const iw3_item* item = iw3_view_items_presentation_item(s);
	if (item == NULL || item->kind != IW3_ITEM_VIDEO || s_media.video_tex.generation == 0 ||
	    !iw3_text_ieq(s_media.video_source, item->path))
	{
		return NULL;
	}
	return &st->block.media_video;
}

bool iw3_items_media_preview(const iw3_view_items_state* st)
{
	if (st == NULL || st->displayed_path.len == 0 || !is_media_kind(st->displayed_kind))
	{
		return false;
	}
	if (st->view_state != NULL && st->view_state->selected.items.count != 1)
	{
		return false;
	}
	return true;
}

bool iw3_view_items_can_play_media(void)
{
	return iw3_items_media_preview(iw3_items_state());
}

struct iw3_av_player* iw3_view_items_player(void)
{
	return s_media.player;
}

bool iw3_view_items_show_playback_menu(void)
{
	iw3_view_items_state* st = iw3_items_state();
	if (!ui_view_shown(&st->block.view))
	{
		return false;
	}
	const bool floating = st->fullscreen_transport;
	const ld_rectf bounds = floating ? st->block.fullscreen_options.control.bounds
	                                 : st->block.video_options.control.bounds;
	const ld_rectf client = st->block.view.bounds;
	const ld_pointf anchor = floating && bounds.width == 0.0f ? (ld_pointf){client.width * 0.5f, client.height - 12.0f}
	                                                          : (ld_pointf){bounds.x, bounds.y + bounds.height};
	return ui_menu_show(&st->block.view, IW3_MENU_PLAYBACK, floating ? ID_FULLSCREEN_OPTIONS : ID_VIDEO_OPTIONS, 0,
	                    anchor) == DD_OK;
}

bool iw3_view_items_media_playing(void)
{
	const iw3_view_items_state* st = iw3_items_state();
	if (s_media.player == NULL || !iw3_items_media_preview(st))
	{
		return false;
	}
	const iw3_playback_status* ps = iw3_av_player_status(s_media.player);
	return ps != NULL && ps->state == IW3_PLAYBACK_PLAYING;
}

bool iw3_view_items_can_seek_steps(void)
{
	const iw3_view_items_state* st = iw3_items_state();
	if (s_media.player == NULL || !iw3_items_media_preview(st))
	{
		return false;
	}
	const iw3_playback_status* ps = iw3_av_player_status(s_media.player);
	if (ps == NULL || !ps->can_seek || ps->duration <= 0)
	{
		return false;
	}
	return iw3_av_can_play(ps->state) || ps->state == IW3_PLAYBACK_PLAYING;
}

static inline int64_t clamp_i64(int64_t v, int64_t lo, int64_t hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

void iw3_view_items_seek_steps(iw3_view_state* s, int32_t steps)
{
	if (steps == 0 || !iw3_view_items_can_seek_steps())
	{
		return;
	}
	const iw3_playback_status* ps = iw3_av_player_status(s_media.player);
	if (ps == NULL)
	{
		return;
	}
	const int64_t step = (int64_t)IW3_DEFAULT_SEEK_STEP_SEC * IW3_TICKS_PER_SECOND;
	const int64_t target = clamp_i64(ps->position + (int64_t)steps * step, 0, ps->duration);
	iw3_av_player_seek(s_media.player, target, false);
	iw3_items_update_transport(s);
}

void iw3_items_open_player(iw3_view_state* s, bool play)
{
	iw3_view_items_state* st = iw3_items_state();
	if (!iw3_items_media_preview(st))
	{
		return;
	}
	if (s_media.player != NULL && iw3_text_ieq(iw3_av_player_path(s_media.player), st->displayed_path))
	{
		const iw3_playback_status* ps = iw3_av_player_status(s_media.player);
		if (ps != NULL && ps->state != IW3_PLAYBACK_ERROR && ps->state != IW3_PLAYBACK_CLOSED)
		{
			if (play)
			{
				iw3_av_player_play(s_media.player);
			}
			iw3_items_update_transport(s);
			return;
		}
	}

	if (s_media.player == NULL)
	{
		const iw3_av_host host = {
			.invalidate_view = player_host_invalidate,
			.queue_ui = player_host_queue_ui,
			.ctx = NULL,
		};
		s_media.player = iw3_av_player_create(host, on_player_status, NULL);
		if (s_media.player == NULL)
		{
			return;
		}
		iw3_av_player_set_picture_handler(s_media.player, on_player_picture, NULL);
	}

	iw3_av_player_volume(s_media.player, volume_of_options(&st->playback));
	iw3_av_player_mute(s_media.player, st->playback.muted);
	iw3_av_player_audio_output(s_media.player,
	                           iw3_text_of(dd_view_of(st->playback.audio_output, sizeof st->playback.audio_output)));

	iw3_av_open_options opt = iw3_av_open_options_default(play);
	opt.planar = true;
	opt.resume = st->playback.resume;
	opt.choose_subtitles = true;

	s_media.shown_state = -1;
	st->shown_subtitle[0] = '\0';
	iw3_av_player_open(s_media.player, st->displayed_path, &opt);
	iw3_items_update_transport(s);
}

void iw3_view_items_play_media(iw3_view_state* s, dd_string path)
{
	iw3_view_items_state* st = iw3_items_state();
	if (!iw3_text_ieq(st->displayed_path, path) || !iw3_items_media_preview(st))
	{
		(void)iw3_items_load(s, path);
	}
	iw3_items_open_player(s, true);
	iw3_items_rebuild_layout(s);
}

void iw3_view_items_play_pause(iw3_view_state* s)
{
	iw3_view_items_state* st = iw3_items_state();
	if (st->slideshow)
	{
		if (iw3_view_items_media_playing())
		{
			st->playback.auto_play = false;
		}
		iw3_view_items_set_slideshow(s, false);
		return;
	}
	if (!iw3_items_media_preview(st))
	{
		return;
	}
	if (iw3_view_items_media_playing())
	{
		iw3_av_player_pause(s_media.player);
		st->playback.auto_play = false;
	}
	else
	{
		iw3_items_open_player(s, true);
		st->playback.auto_play = true;
	}
	iw3_items_update_transport(s);
}

void iw3_view_items_toggle_mute(iw3_view_state* s)
{
	iw3_view_items_state* st = iw3_items_state();
	st->playback.muted = !st->playback.muted;
	if (s_media.player != NULL)
	{
		iw3_av_player_mute(s_media.player, st->playback.muted);
	}
	iw3_items_update_transport(s);
}

bool iw3_view_items_muted(void)
{
	return iw3_items_state()->playback.muted;
}

void iw3_view_items_set_playback(iw3_view_state* s, const iw3_playback_options* options)
{
	if (options == NULL)
	{
		return;
	}
	iw3_view_items_state* st = iw3_items_state();
	st->playback = *options;
	st->playback.volume = iw3_clamp_i32(st->playback.volume, 0, (int32_t)llround((double)IW3_LOUDEST_VOLUME * 100.0));
	if (s_media.player != NULL)
	{
		iw3_av_player_volume(s_media.player, volume_of_options(&st->playback));
		iw3_av_player_mute(s_media.player, st->playback.muted);
		iw3_av_player_audio_output(s_media.player, iw3_text_of(dd_view_of(st->playback.audio_output,
		                                                                  sizeof st->playback.audio_output)));
	}
	iw3_items_update_transport(s);
}

const iw3_playback_options* iw3_view_items_playback(void)
{
	return &iw3_items_state()->playback;
}

const iw3_playback_status* iw3_view_items_playback_status(void)
{
	return s_media.player != NULL && iw3_items_media_preview(iw3_items_state()) ? iw3_av_player_status(s_media.player)
	                                                                            : NULL;
}

bool iw3_view_items_select_playback_stream(int32_t index)
{
	const iw3_playback_status* status = iw3_view_items_playback_status();
	if (status == NULL)
	{
		return false;
	}
	if (index == -1)
	{
		iw3_av_player_select_stream(s_media.player, IW3_STREAM_SUBTITLE, -1);
		return true;
	}
	for (size_t i = 0; i < status->stream_count; ++i)
	{
		const iw3_playable_stream* stream = &status->streams[i];
		if (stream->index == index)
		{
			if (!stream->selected)
			{
				iw3_av_player_select_stream(s_media.player, stream->kind, index);
			}
			return true;
		}
	}
	return false;
}

dd_string iw3_view_items_audio_output_played(void)
{
	const iw3_view_items_state* st = iw3_items_state();
	return iw3_text_of(dd_view_of(st->played_output, sizeof st->played_output));
}

dd_string iw3_view_items_subtitle(void)
{
	const iw3_view_items_state* st = iw3_items_state();
	return iw3_text_of(dd_view_of(st->shown_subtitle, sizeof st->shown_subtitle));
}

const iw3_av_visualizer_frame* iw3_view_items_presented_audio(const iw3_view_state* s)
{
	const iw3_item* item = iw3_view_items_presentation_item(s);
	if (item == NULL || item->kind != IW3_ITEM_AUDIO || iw3_retro_is_rendered(item->path))
	{
		return NULL;
	}
	return iw3_text_ieq(item->path, s_media.spectrum_source) ? &s_media.spectrum : &quiet_spectrum;
}

bool iw3_view_items_presentation_paused(dd_string source)
{
	const iw3_playback_status* status = iw3_view_items_playback_status();
	return status != NULL && source.len != 0 && iw3_text_ieq(source, iw3_av_player_path(s_media.player)) &&
	       iw3_av_can_play(status->state) && (status->has_video || status->has_audio);
}

void iw3_items_publish_spectrum(dd_string source, const iw3_av_visualizer_frame* frame)
{
	const iw3_view_items_state* st = iw3_items_state();
	if (frame != NULL && st->displayed_kind == IW3_ITEM_AUDIO && iw3_items_media_preview(st) &&
	    iw3_text_ieq(source, st->displayed_path))
	{
		set_spectrum(st->displayed_path, frame);
	}
}

static void clear_bitmap_captions(void)
{
	draw_textures* textures = pf_textures();
	if (textures != NULL)
	{
		for (size_t i = 0; i < s_media.caption_bitmaps.count; ++i)
		{
			const iw3_bitmap_caption* caption = iw3_array_at(&s_media.caption_bitmaps, i);
			draw_textures_remove(textures, caption->texture);
		}
	}
	iw3_array_free(&s_media.caption_bitmaps);
	s_media.caption_key = 0;
}

static bool update_bitmap_captions(void)
{
	draw_textures* textures = pf_textures();
	bool invalidated = false;
	for (size_t i = 0; i < s_media.caption_bitmaps.count; ++i)
	{
		const iw3_bitmap_caption* caption = iw3_array_at(&s_media.caption_bitmaps, i);
		if (textures == NULL || draw_textures_get(textures, caption->texture) == NULL)
		{
			invalidated = true;
			break;
		}
	}
	iw3_array shown;
	iw3_array_init(&shown, sizeof(iw3_subtitle_event));
	ld_size video = {0};
	const uint64_t key = iw3_av_player_bitmap_subtitles(s_media.player, invalidated ? 0 : s_media.caption_key, &shown,
	                                                    &video);
	const bool changed = invalidated || key != s_media.caption_key;
	if (changed)
	{
		clear_bitmap_captions();
		iw3_array_init(&s_media.caption_bitmaps, sizeof(iw3_bitmap_caption));
		if (textures != NULL && video.width > 0 && video.height > 0)
		{
			s_media.caption_key = key;
			for (size_t i = 0; i < shown.count; ++i)
			{
				const iw3_subtitle_event* event = iw3_array_at(&shown, i);
				for (size_t j = 0; j < event->bitmaps.count; ++j)
				{
					const iw3_subtitle_bitmap* bitmap = iw3_array_at(&event->bitmaps, j);
					draw_texture_ref texture = {0};
					const dd_status status = draw_textures_put(textures, iw3_image_view(bitmap->surface), &texture);
					if (status != DD_OK)
					{
						iw3_log(iw3_cs("subtitle texture"), dd_status_name(status));
						continue;
					}
					iw3_bitmap_caption* caption = iw3_array_push(&s_media.caption_bitmaps);
					if (caption == NULL)
					{
						iw3_log(iw3_cs("subtitle texture"), dd_status_name(DD_NO_MEMORY));
						draw_textures_remove(textures, texture);
						continue;
					}
					*caption = (iw3_bitmap_caption){
						.texture = texture,
						.bounds = {bitmap->bounds.x / video.width, bitmap->bounds.y / video.height,
					               bitmap->bounds.width / video.width, bitmap->bounds.height / video.height},
					};
				}
			}
		}
	}
	for (size_t i = 0; i < shown.count; ++i)
	{
		iw3_subtitle_event_free(iw3_array_at(&shown, i));
	}
	iw3_array_free(&shown);
	return changed;
}

void iw3_view_items_paint_subtitle(const ui_paint_event* p)
{
	const dd_string subtitle = iw3_view_items_subtitle();
	const int32_t width = p->pixels.right - p->pixels.left;
	const int32_t height = p->pixels.bottom - p->pixels.top;
	if (s_media.caption_bitmaps.count != 0)
	{
		draw_list_clip_push(p->rec, p->pixels);
		for (size_t i = 0; i < s_media.caption_bitmaps.count; ++i)
		{
			const iw3_bitmap_caption* caption = iw3_array_at(&s_media.caption_bitmaps, i);
			const iw3_rectd b = caption->bounds;
			const ld_rect dst = {p->pixels.left + (int32_t)llround(b.x * width),
			                     p->pixels.top + (int32_t)llround(b.y * height),
			                     p->pixels.left + (int32_t)llround((b.x + b.width) * width),
			                     p->pixels.top + (int32_t)llround((b.y + b.height) * height)};
			const draw_textures* textures = pf_textures();
			const dd_image_view* image = textures != NULL ? draw_textures_get(textures, caption->texture) : NULL;
			if (image != NULL)
			{
				const ld_rect src = {0, 0, image->width, image->height};
				draw_list_image(p->rec, caption->texture, dst, src, 0, 1.0f, DRAW_SAMPLER_BILINEAR);
			}
		}
		draw_list_clip_pop(p->rec);
		return;
	}
	if (subtitle.len == 0 || p->text == NULL || width < 32 || height < 32)
	{
		return;
	}
	const int32_t inset = iw3_max_i32(4, height / 20);
	const draw_font_desc desc = {.size = (float)iw3_max_i32(12, height / 20), .weight = 600};
	draw_font font = 0;
	(void)draw_font_make(p->text, &desc, &font);
	const draw_text_layout* layout = NULL;
	if (font == 0 ||
	    draw_text_layout_build(p->text, p->scratch, font, DRAW_TEXT_MULTILINE_CENTRE, subtitle, width - 2 * inset, 0,
	                           &layout) != DD_OK ||
	    layout == NULL)
	{
		return;
	}
	const ld_point at = {p->pixels.left + inset, p->pixels.bottom - inset - layout->extent.height};
	for (int32_t y = -1; y <= 1; ++y)
	{
		for (int32_t x = -1; x <= 1; ++x)
		{
			draw_list_text(p->rec, layout, (ld_point){at.x + x, at.y + y}, draw_color_rgba8(0, 0, 0, 255),
			               (draw_highlight_view){0});
		}
	}
	draw_list_text(p->rec, layout, at, draw_color_rgba8(255, 255, 255, 255), (draw_highlight_view){0});
}

bool iw3_items_plays_on_open(const iw3_view_items_state* st)
{
	if (st == NULL)
	{
		return false;
	}
	const iw3_playback_status* ps = s_media.player != NULL ? iw3_av_player_status(s_media.player) : NULL;
	const iw3_playback_state pstate = ps != NULL ? ps->state : IW3_PLAYBACK_CLOSED;
	const bool open = s_media.player != NULL && iw3_text_ieq(iw3_av_player_path(s_media.player), st->displayed_path) &&
	                  pstate != IW3_PLAYBACK_CLOSED && pstate != IW3_PLAYBACK_ERROR;
	return st->slideshow || st->play_next || (st->playback.auto_play && !open);
}

bool iw3_view_items_stop_media(iw3_view_state* s)
{
	iw3_view_items_state* st = iw3_items_state();
	st->block.fullscreen_scrubber.dragging = 0;
	bool stopped = false;
	iw3_display_state* const disp = current_display(s);
	if (disp != NULL && disp->c64 != NULL)
	{
		iw3_view_state_stop_c64(s != NULL ? s : iw3_view_state_instance());
		free_c64_tex();
		st->holding_screen = false;
		stopped = true;
	}
	if (s_media.player != NULL)
	{
		iw3_av_player_destroy(s_media.player);
		s_media.player = NULL;
		stopped = true;
	}
	s_media.shown_state = -1;
	st->shown_subtitle[0] = '\0';
	clear_bitmap_captions();
	set_spectrum(iw3_string_empty(), &quiet_spectrum);
	clear_video_frame(st);
	iw3_items_update_transport(s);
	return stopped;
}

static void update_scrubber(ui_view* view, uint32_t id, ui_slider_state* slider, double value, bool enabled,
                            bool tracks_changed)
{
	const bool moved = !slider->dragging && slider->value != value;
	if (moved)
	{
		slider->value = value;
	}
	if (ui_view_shown(view))
	{
		if (((slider->control.flags & UI_DISABLED) == 0) != enabled)
		{
			ui_enable(view, id, enabled);
		}
		else if (moved || tracks_changed)
		{
			ui_changed(view, id, 0);
		}
	}
}

void iw3_items_update_transport(iw3_view_state* s)
{
	sync_transport(s, true);
}

static void sync_transport(iw3_view_state* s, bool sync_visibility)
{
	iw3_view_items_state* st = iw3_items_state();
	const bool compare = iw3_items_comparing_videos(s);
	const bool show = iw3_items_media_preview(st) || compare;
	const bool audio = show && !compare && s != NULL && s->is_full_screen && st->displayed_kind == IW3_ITEM_AUDIO;
	ui_view* const view = &st->block.view;
	const bool shown = ui_view_shown(view);
	if (shown && sync_visibility)
	{
		ui_show(view, ID_VIDEO_TRANSPORT, show && !(audio && st->fullscreen_transport));
		const float width = view->bounds.width;
		const bool lanes = audio && width >= 600.0f;
		ui_show(view, ID_AUDIO_LEFT, lanes);
		ui_show(view, ID_AUDIO_RIGHT, lanes);
		ui_show(view, ID_AUDIO_COMPACT_INFO, audio && !lanes);
		ui_show(view, ID_VIDEO_PLAY_PAUSE, !compare);
		ui_show(view, ID_VIDEO_OPTIONS, !compare);
		const bool clocks = !audio || width >= 320.0f;
		ui_show(view, ID_VIDEO_ELAPSED, clocks);
		ui_show(view, ID_VIDEO_TOTAL, clocks);
	}
	if (show)
	{
		int64_t pos = 0;
		int64_t dur = 0;
		int64_t tracks[2] = {0};
		bool playing = false;
		bool can_seek = false;
		const iw3_playback_status* ps = !compare && s_media.player != NULL ? iw3_av_player_status(s_media.player)
		                                                                   : NULL;
		if (ps == NULL || !ps->has_duration)
		{
			const iw3_item_metadata* md = cached_metadata(st->displayed_path);
			if (md != NULL && md->has_duration)
			{
				dur = md->duration;
			}
		}
		if (compare)
		{
			const iw3_item* a;
			const iw3_item* b;
			if (iw3_items_active_pair(s, &a, &b))
			{
				tracks[0] = st->compare_video_duration[0] > 0 ? st->compare_video_duration[0]
				                                              : a->duration_ms * (IW3_TICKS_PER_SECOND / 1000);
				tracks[1] = st->compare_video_duration[1] > 0 ? st->compare_video_duration[1]
				                                              : b->duration_ms * (IW3_TICKS_PER_SECOND / 1000);
				dur = tracks[0] > tracks[1] ? tracks[0] : tracks[1];
			}
			pos = (int64_t)((double)dur * st->compare_video_pos);
			can_seek = true;
		}
		else if (ps != NULL)
		{
			playing = ps->state == IW3_PLAYBACK_PLAYING;
			can_seek = ps->can_seek;
			if (ps->has_duration)
			{
				dur = ps->duration;
			}
			pos = ps->position;
		}

		const int64_t seconds = pos > 0 ? pos / IW3_TICKS_PER_SECOND : 0;
		const bool elapsed_changed = st->block.video_elapsed_buf[0] == '\0' || seconds != st->timeline_elapsed_seconds;
		const bool duration_changed = st->block.video_total_buf[0] == '\0' ||
		                              dur / IW3_TICKS_PER_SECOND != st->timeline_duration / IW3_TICKS_PER_SECOND;
		if (elapsed_changed)
		{
			st->timeline_elapsed_seconds = seconds;
			format_mm_ss(pos, dd_slice_of(st->block.video_elapsed_buf, sizeof st->block.video_elapsed_buf));
			if (shown)
			{
				ui_update(view, ID_VIDEO_ELAPSED);
				ui_update(view, ID_FULLSCREEN_TIME);
			}
		}
		if (duration_changed)
		{
			format_mm_ss(dur, dd_slice_of(st->block.video_total_buf, sizeof st->block.video_total_buf));
			if (shown)
			{
				ui_update(view, ID_VIDEO_TOTAL);
				ui_update(view, ID_FULLSCREEN_TOTAL);
			}
		}
		if (elapsed_changed || duration_changed)
		{
			snprintf(st->block.video_time_buf, sizeof st->block.video_time_buf, "%.24s / %.24s",
			         st->block.video_elapsed_buf, st->block.video_total_buf);
		}
		const uint32_t icon = playing ? IW3_ICON_PAUSE : IW3_ICON_PLAY;
		if (st->block.video_play_pause.icon != icon || (st->block.video_play_pause.checked != 0) != playing ||
		    st->block.fullscreen_play.icon != icon || (st->block.fullscreen_play.checked != 0) != playing)
		{
			st->block.video_play_pause.checked = playing ? 1u : 0u;
			st->block.video_play_pause.icon = icon;
			st->block.fullscreen_play.checked = st->block.video_play_pause.checked;
			st->block.fullscreen_play.icon = icon;
			if (shown)
			{
				ui_update(view, ID_VIDEO_PLAY_PAUSE);
				ui_update(view, ID_FULLSCREEN_PLAY);
			}
		}
		st->timeline_duration = dur;
		st->block.video_scrubber.wheel_step = dur > 0 ? (1000.0 * IW3_DEFAULT_SEEK_STEP_SEC * IW3_TICKS_PER_SECOND) /
		                                                    (double)dur
		                                              : 0.0;
		st->block.fullscreen_scrubber.wheel_step = st->block.video_scrubber.wheel_step;
		bool tracks_changed = false;
		for (size_t i = 0; i < 2; ++i)
		{
			const float fraction = dur > 0 ? (float)((double)tracks[i] / (double)dur) : 0.0f;
			tracks_changed = tracks_changed || st->block.video_scrubber.track_fraction[i] != fraction;
			st->block.video_scrubber.track_fraction[i] = fraction;
		}
		const double value = dur > 0 ? iw3_clamp_f64((double)pos / (double)dur * 1000.0, 0.0, 1000.0) : 0.0;
		update_scrubber(view, ID_VIDEO_SCRUBBER, &st->block.video_scrubber,
		                compare ? st->compare_video_pos * 1000.0 : value, can_seek, tracks_changed);
		update_scrubber(view, ID_FULLSCREEN_SCRUBBER, &st->block.fullscreen_scrubber, value, !compare && can_seek,
		                false);
	}
	iw3_items_update_screen_saver(st);
}

void iw3_items_update_screen_saver(iw3_view_items_state* st)
{
	if (st == NULL)
	{
		return;
	}
	const bool hold = iw3_view_items_media_playing() || st->slideshow || iw3_frame_is_full_screen() ||
	                  iw3_view_items_machine_running();
	if (hold == st->holding_screen)
	{
		return;
	}
	st->holding_screen = hold;
	if (!iw3_frame_has_window_test_host())
	{
		(void)pf_keep_awake(hold);
	}
}

/* ---- Slideshow & sequence advance ---------------------------------------------------------------------------- */

static int32_t next_viewable_index(const iw3_view_state* s, int32_t from, int32_t direction)
{
	if (s == NULL || direction == 0)
	{
		return -1;
	}
	const int32_t count = (int32_t)s->listing.order.count;
	for (int32_t i = from + direction; i >= 0 && i < count; i += direction)
	{
		const iw3_item* it = iw3_listing_at_order(&s->listing, (size_t)i);
		if (it != NULL && is_viewable_kind(it->kind))
		{
			return i;
		}
	}
	return -1;
}

static int32_t current_focus_order_index(const iw3_view_state* s)
{
	if (s == NULL || s->focus_key == 0)
	{
		return -1;
	}
	const int32_t count = (int32_t)s->listing.order.count;
	for (int32_t i = 0; i < count; ++i)
	{
		const iw3_item* it = iw3_listing_at_order(&s->listing, (size_t)i);
		if (it != NULL && it->key == s->focus_key)
		{
			return i;
		}
	}
	return -1;
}

static void show_slide(iw3_view_state* s, size_t index)
{
	if (s == NULL || index >= s->listing.order.count)
	{
		return;
	}
	iw3_view_items_state* st = iw3_items_state();
	const iw3_item* it = iw3_listing_at_order(&s->listing, index);
	if (it == NULL)
	{
		return;
	}
	st->stepping_slideshow = true;
	iw3_view_items_select_index((int32_t)index, false, false);
	st->stepping_slideshow = false;
	st->slide_shown_at = (double)iw3_now_ms() / 1000.0;
}

static void continue_sequence(iw3_view_state* s, iw3_sequence_end end)
{
	if (s == NULL)
	{
		return;
	}
	const int32_t current = current_focus_order_index(s);
	end.can_next = current >= 0 && (size_t)current < s->listing.order.count;
	int32_t next = -1;
	if (end.can_next && end.repeat != IW3_REPEAT_ONE && (end.slideshow || end.auto_advance))
	{
		next = next_viewable_index(s, current, 1);
		end.has_next = next >= 0;
		end.next_is_current = next == current;
		if (next < 0 && end.repeat == IW3_REPEAT_ALL)
		{
			next = next_viewable_index(s, -1, 1);
			end.has_wrapped = next >= 0;
			end.wrapped_is_current = next == current;
		}
	}

	const iw3_playback_status* ps = s_media.player != NULL ? iw3_av_player_status(s_media.player) : NULL;
	const bool failed = ps != NULL && ps->state == IW3_PLAYBACK_ERROR;
	iw3_media_advance_kind action = iw3_av_advance(&end);
	if (action == IW3_ADVANCE_HOLD && failed)
	{
		action = IW3_ADVANCE_STOP;
	}

	iw3_view_items_state* st = iw3_items_state();
	switch (action)
	{
	case IW3_ADVANCE_HOLD:
		if (end.media_ended && s_media.player != NULL)
		{
			iw3_av_player_play(s_media.player);
		}
		else
		{
			st->slide_shown_at = (double)iw3_now_ms() / 1000.0;
		}
		break;
	case IW3_ADVANCE_NEXT:
		if (next >= 0)
		{
			st->play_next = true;
			show_slide(s, (size_t)next);
			st->play_next = false;
		}
		break;
	case IW3_ADVANCE_STOP:
		if (end.media_ended && s_media.player != NULL && !failed)
		{
			iw3_av_player_seek(s_media.player, 0, false);
		}
		if (st->slideshow)
		{
			iw3_view_items_set_slideshow(s, false);
		}
		break;
	case IW3_ADVANCE_NONE: break;
	}
}

static void follow_playback(iw3_view_state* s)
{
	iw3_view_items_state* st = iw3_items_state();
	const iw3_playback_status* ps = s_media.player != NULL ? iw3_av_player_status(s_media.player) : NULL;
	const bool ended = ps != NULL && iw3_items_media_preview(st) && ps->state == IW3_PLAYBACK_ENDED;
	if (!ended)
	{
		st->end_followed = false;
	}
	if (!ended || st->end_followed)
	{
		return;
	}
	st->end_followed = true;
	iw3_sequence_end end;
	memset(&end, 0, sizeof end);
	end.playable = true;
	end.media_ended = true;
	end.repeat = st->playback.repeat;
	end.auto_advance = st->playback.auto_advance;
	continue_sequence(s, end);
}

void iw3_items_step_slideshow(iw3_view_state* s)
{
	iw3_view_items_state* st = iw3_items_state();
	if (!st->slideshow || s == NULL)
	{
		return;
	}
	const iw3_playback_status* ps = s_media.player != NULL ? iw3_av_player_status(s_media.player) : NULL;
	const double now = (double)iw3_now_ms() / 1000.0;
	iw3_sequence_end end;
	memset(&end, 0, sizeof end);
	end.slideshow = true;
	end.photo = st->displayed_kind == IW3_ITEM_IMAGE;
	end.playable = iw3_items_media_preview(st);
	end.media_ended = end.playable && ps != NULL &&
	                  (ps->state == IW3_PLAYBACK_ENDED || ps->state == IW3_PLAYBACK_ERROR);
	end.photo_elapsed = end.photo && now >= st->slide_shown_at + (double)IW3_SLIDESHOW_DELAY_SEC;
	end.repeat = st->playback.repeat;
	end.auto_advance = st->playback.auto_advance;
	continue_sequence(s, end);
}

bool iw3_view_items_slideshow(void)
{
	return iw3_items_state()->slideshow;
}

bool iw3_view_items_can_slideshow(void)
{
	const iw3_view_state* s = iw3_items_state()->view_state;
	if (s == NULL)
	{
		return false;
	}
	for (size_t i = 0; i < s->listing.items.count; ++i)
	{
		const iw3_item* it = (const iw3_item*)iw3_array_at(&s->listing.items, i);
		if (is_viewable_kind(it->kind))
		{
			return true;
		}
	}
	return false;
}

void iw3_view_items_set_slideshow(iw3_view_state* s, bool on)
{
	iw3_view_items_state* st = iw3_items_state();
	if (st->slideshow == on)
	{
		return;
	}
	if (!on)
	{
		st->slideshow = false;
		if (iw3_view_items_media_playing())
		{
			iw3_av_player_pause(s_media.player);
		}
		iw3_items_update_transport(s);
		iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
		return;
	}
	if (s == NULL)
	{
		return;
	}
	const int32_t focus = current_focus_order_index(s);
	int32_t start = -1;
	if (focus >= 0)
	{
		const iw3_item* cur = iw3_listing_at_order(&s->listing, (size_t)focus);
		if (cur != NULL && is_viewable_kind(cur->kind))
		{
			start = focus;
		}
	}
	if (start < 0)
	{
		start = next_viewable_index(s, focus, 1);
	}
	if (start < 0)
	{
		start = next_viewable_index(s, -1, 1);
	}
	if (start < 0)
	{
		return;
	}
	st->slideshow = true;
	iw3_items_update_screen_saver(st);
	show_slide(s, (size_t)start);
	if (iw3_items_media_preview(st))
	{
		iw3_items_open_player(s, true);
	}
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
}

/* ---- Retro routing (ImageCanvasRetro.cpp) -------------------------------------------------------------------- */

static void ensure_monitors_init(void)
{
	if (s_media.monitors_init)
	{
		return;
	}
	iw3_view_items_state* st = iw3_items_state();
	iw3_display_state* disp = st->view_state != NULL ? st->view_state->display : NULL;
	iw3_sid_monitor_init(&s_media.sid_monitor, disp, true, false);
	iw3_tracker_monitor_init(&s_media.tracker_monitor, disp, true);
	st->block.media_monitor.wants = UI_CANVAS_POINTER | UI_CANVAS_HOVER | UI_CANVAS_WHEEL | UI_CANVAS_KEYS |
	                                UI_CANVAS_SNAPSHOT;
	s_media.monitors_init = true;
}

static uint64_t preview_generation;

static void clear_reader(iw3_view_items_state* st)
{
	++preview_generation;
	if (st != NULL)
	{
		ui_unbind(&st->block.view, ID_DOC_MARKDOWN);
		ui_unbind(&st->block.view, ID_BELOW_LIST);
		ui_unbind(&st->block.view, ID_BELOW_CODE);
		ui_unbind(&st->block.view, ID_BELOW_HEX);
	}
	iw3_csv_clear(&s_media.csv);
	iw3_document_text_free(&s_media.decoded);
	if (s_media.doc_buf != NULL)
	{
		txt_buffer_destroy(s_media.doc_buf, iw3_alloc());
		s_media.doc_buf = NULL;
	}
	iw3_array_clear(&s_media.doc_bytes);
	s_media.doc_is_text = false;
	s_media.doc_is_hex = false;
}

static void retro_clear_below(iw3_view_items_state* st)
{
	clear_reader(st);
	iw3_archive_clear(&s_media.browser);
	iw3_array_free(&s_media.entries);
	iw3_array_free(&s_media.zip_directory);
	s_media.inside_zip = false;
}

typedef struct iw3_directory_entry
{
	uint64_t key;
	dd_string name;
	uint64_t size;
	uint32_t compressed, offset, crc;
	uint16_t flags, method;
} iw3_directory_entry;

typedef struct iw3_preview_job
{
	uint64_t generation;
	dd_string path;
	uint64_t size;
	bool commodore;
	bool zip;
	iw3_directory_entry member;
	char name[IW3_PATH_CAP];
	dd_status status;
	iw3_array bytes;
	iw3_document_text decoded;
	iw3_array directory;
	iw3_archive_browser browser;
	iw3_array entries;
} iw3_preview_job;

static dd_status read_preview_range(sys_file* file, uint64_t offset, size_t want, iw3_array* out)
{
	iw3_array_init(out, 1);
	if (want == 0) return DD_OK;
	dd_status status = iw3_array_reserve(out, want);
	if (status != DD_OK) return status;
	size_t got = 0;
	status = sys_file_read_at(file, offset, dd_slice_u8_make(out->p, want), &got, NULL);
	if (status != DD_OK) return status;
	if (got != want) return DD_CHANGED;
	out->count = got;
	return DD_OK;
}

static uint16_t zip_word(const uint8_t* p)
{
	return (uint16_t)(p[0] | (uint16_t)p[1] << 8);
}

static uint32_t zip_dword(const uint8_t* p)
{
	return zip_word(p) | ((uint32_t)zip_word(p + 2) << 16);
}

/* Listing needs only the central directory. Never interpret a member name as a path on disk. */
static dd_status read_zip_directory(sys_file* file, iw3_preview_job* job)
{
	const size_t length = job->size < 65557 ? (size_t)job->size : 65557;
	if (length < 22) return DD_MALFORMED;
	iw3_array tail;
	dd_status status = read_preview_range(file, job->size - length, length, &tail);
	if (status != DD_OK)
	{
		iw3_array_free(&tail);
		return status;
	}
	size_t at = length - 22;
	while (zip_dword(tail.p + at) != 0x06054b50 || zip_word(tail.p + at + 20) != length - at - 22)
	{
		if (at == 0)
		{
			iw3_array_free(&tail);
			return DD_MALFORMED;
		}
		--at;
	}
	const uint8_t* end = tail.p + at;
	const uint16_t count = zip_word(end + 10);
	const uint32_t size = zip_dword(end + 12);
	const uint32_t offset = zip_dword(end + 16);
	const bool split = zip_dword(end + 4) != 0 || zip_word(end + 8) != count;
	iw3_array_free(&tail);
	if (split || count == UINT16_MAX || offset == UINT32_MAX || size > 4u * 1024u * 1024u) return DD_LIMIT;
	if ((uint64_t)offset + size > job->size - length + at || count > size / 46) return DD_MALFORMED;
	status = read_preview_range(file, offset, size, &job->directory);
	if (status != DD_OK) return status;
	iw3_array_init(&job->entries, sizeof(iw3_directory_entry));
	iw3_array_init(&job->browser.rows, sizeof(iw3_archive_row));
	at = 0;
	for (uint32_t i = 0; i < count; ++i)
	{
		if (size - at < 46) return DD_MALFORMED;
		const uint8_t* entry = job->directory.p + at;
		const size_t name = zip_word(entry + 28);
		const size_t record = 46 + name + zip_word(entry + 30) + zip_word(entry + 32);
		if (zip_dword(entry) != 0x02014b50 || record > size - at || name == 0) return DD_MALFORMED;
		if (zip_dword(entry + 24) == UINT32_MAX) return DD_LIMIT;
		iw3_directory_entry* row = iw3_array_push(&job->entries);
		if (row == NULL) return DD_NO_MEMORY;
		*row = (iw3_directory_entry){.key = i + 1,
		                             .name = dd_string_make(entry + 46, name),
		                             .size = zip_dword(entry + 24),
		                             .compressed = zip_dword(entry + 20),
		                             .offset = zip_dword(entry + 42),
		                             .crc = zip_dword(entry + 16),
		                             .flags = zip_word(entry + 8),
		                             .method = zip_word(entry + 10)};
		if (!txt_utf8_valid(row->name) || memchr(row->name.p, 0, name) != NULL) return DD_UNSUPPORTED;
		const unsigned date = zip_word(entry + 14);
		iw3_archive_row* record_row = iw3_array_push(&job->browser.rows);
		if (record_row == NULL) return DD_NO_MEMORY;
		*record_row = (iw3_archive_row){.key = row->key, .path = row->name, .size = row->size};
		if (date)
			snprintf(record_row->date, sizeof record_row->date, "%04u-%02u-%02u", 1980u + (date >> 9),
			         (date >> 5) & 15u, date & 31u);
		at += record;
	}
	return iw3_archive_prepare(&job->browser);
}

static dd_status read_zip_member(sys_file* file, iw3_preview_job* job)
{
	const iw3_directory_entry* m = &job->member;
	if ((m->flags & 1) || (m->method != 0 && m->method != 8)) return DD_UNSUPPORTED;
	uint8_t header[30];
	size_t got = 0;
	dd_status status = sys_file_read_at(file, m->offset, dd_slice_of(header, sizeof header), &got, NULL);
	if (status != DD_OK) return status;
	if (got != sizeof header || zip_dword(header) != 0x04034b50 || zip_word(header + 8) != m->method ||
	    zip_word(header + 26) != m->name.len || (zip_word(header + 6) & 1))
		return DD_CHANGED;
	const uint64_t start = (uint64_t)m->offset + sizeof header;
	const uint64_t data = start + m->name.len + zip_word(header + 28);
	if (data + m->compressed > job->size || (!m->method && m->size != m->compressed)) return DD_MALFORMED;
	iw3_array name;
	status = read_preview_range(file, start, m->name.len, &name);
	if (status == DD_OK && memcmp(name.p, m->name.p, m->name.len) != 0) status = DD_CHANGED;
	iw3_array_free(&name);
	if (status != DD_OK) return status;
	job->size = m->size;
	const size_t want = m->size < 262144 ? (size_t)m->size : 262144;
	if (!want) return DD_OK;
	if (m->method == 0) status = read_preview_range(file, data, want, &job->bytes);
	else
	{
		iw3_array input;
		const size_t limit = m->compressed < 524288 ? m->compressed : 524288;
		status = read_preview_range(file, data, limit, &input);
		iw3_array_init(&job->bytes, 1);
		if (status == DD_OK) status = iw3_array_reserve(&job->bytes, want + 1);
		if (status == DD_OK)
		{
			z_stream stream = {0};
			stream.next_in = input.p;
			stream.avail_in = (uInt)limit;
			stream.next_out = job->bytes.p;
			stream.avail_out = (uInt)(want + 1);
			if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) status = DD_NO_MEMORY;
			else
			{
				const int result = inflate(&stream, Z_FINISH);
				if (m->size == want ? result != Z_STREAM_END || stream.total_out != want
				                    : result != Z_BUF_ERROR || stream.total_out != want + 1)
					status = DD_MALFORMED;
				else job->bytes.count = want;
				inflateEnd(&stream);
			}
		}
		iw3_array_free(&input);
	}
	if (status == DD_OK && m->size == want && crc32(0, job->bytes.p, (uInt)want) != m->crc) status = DD_CHANGED;
	if (status != DD_OK) iw3_array_clear(&job->bytes);
	return status;
}

static iw3_display_state* current_display(iw3_view_state* s)
{
	if (s != NULL && s->display != NULL)
	{
		return s->display;
	}
	iw3_view_state* const inst = iw3_view_state_instance();
	return inst != NULL ? inst->display : NULL;
}

static iw3_display_state* ensure_display(iw3_view_state* s)
{
	iw3_view_state* const vs = s != NULL ? s : iw3_view_state_instance();
	if (vs == NULL)
	{
		return NULL;
	}
	if (vs->display == NULL)
	{
		vs->display = iw3_display_state_create(&vs->common_display_state);
	}
	return vs->display;
}

static void free_c64_tex(void)
{
	draw_textures* const textures = iw3_items_textures();
	if (textures != NULL && s_media.c64_tex.generation != 0)
	{
		draw_textures_remove(textures, s_media.c64_tex);
	}
	s_media.c64_tex = (draw_texture_ref){0};
	s_media.c64_frame = 0;
}

static void clear_c64_ui(void)
{
	if (s_media.c64_disk_init)
	{
		iw3_c64_disk_free(&s_media.c64_disk);
		s_media.c64_disk_init = false;
	}
	s_media.c64_is_cart = false;
	free_c64_tex();
}

static void sync_display_retro(iw3_view_state* s)
{
	iw3_view_items_state* const st = iw3_items_state();
	const bool needs_display = s_media.retro_kind == IW3_PREVIEW_SID || s_media.retro_kind == IW3_PREVIEW_TRACKER;
	iw3_display_state* const disp = needs_display ? ensure_display(s) : current_display(s);
	if (disp == NULL)
	{
		return;
	}
	ensure_monitors_init();
	s_media.sid_monitor.display = disp;
	s_media.tracker_monitor.display = disp;

	bool changed = false;
	if (s_media.retro_kind == IW3_PREVIEW_SID)
	{
		const iw3_av_sid_render* const next_sid = iw3_retro_playing_sid(st->displayed_path);
		if (next_sid != disp->sid)
		{
			if (disp->sid != NULL)
			{
				iw3_av_sid_render_release(disp->sid);
			}
			disp->sid = next_sid;
			iw3_sid_monitor_tune_changed(&s_media.sid_monitor, &st->block.view);
			changed = true;
		}
		else if (next_sid != NULL)
		{
			iw3_av_sid_render_release(next_sid);
		}
		if (disp->tracker != NULL)
		{
			iw3_tracker_tune_render_release(disp->tracker);
			disp->tracker = NULL;
		}
	}
	else if (s_media.retro_kind == IW3_PREVIEW_TRACKER)
	{
		iw3_tracker_tune_render* const next_tr = iw3_retro_playing_tracker(st->displayed_path);
		if (next_tr != disp->tracker)
		{
			if (disp->tracker != NULL)
			{
				iw3_tracker_tune_render_release(disp->tracker);
			}
			disp->tracker = next_tr;
			iw3_tracker_monitor_tune_changed(&s_media.tracker_monitor, &st->block.view);
			changed = true;
		}
		else if (next_tr != NULL)
		{
			iw3_tracker_tune_render_release(next_tr);
		}
		if (disp->sid != NULL)
		{
			iw3_av_sid_render_release(disp->sid);
			disp->sid = NULL;
		}
	}
	else
	{
		if (disp->sid != NULL)
		{
			iw3_av_sid_render_release(disp->sid);
			disp->sid = NULL;
		}
		if (disp->tracker != NULL)
		{
			iw3_tracker_tune_render_release(disp->tracker);
			disp->tracker = NULL;
		}
	}

	if ((s_media.retro_kind == IW3_PREVIEW_SID || s_media.retro_kind == IW3_PREVIEW_TRACKER) && s_media.player != NULL)
	{
		const iw3_playback_status* const ps = iw3_av_player_status(s_media.player);
		if (ps != NULL)
		{
			const double pos = (double)ps->position / (double)IW3_TICKS_PER_SECOND;
			if (!disp->has_position_override || fabs(disp->position_override - pos) > 0.005)
			{
				disp->has_position_override = true;
				disp->position_override = pos;
				changed = true;
			}
		}
	}
	else
	{
		disp->has_position_override = false;
	}

	if (changed && ui_view_shown(&st->block.view) && !st->audio_details)
	{
		ui_changed(&st->block.view, ID_MEDIA_MONITOR, 0);
	}
}

static void retro_load_commodore(iw3_view_items_state* st, dd_string path)
{
	iw3_display_state* const disp = ensure_display(st != NULL ? st->view_state : NULL);
	if (disp != NULL)
	{
		iw3_array_free(&disp->selected_item_data);
		disp->selected_item_data = s_media.doc_bytes;
		s_media.doc_bytes = (iw3_array){0};
		disp->disk_selection = 0;
		disp->disk_first_row = 0;
		if (st != NULL && st->view_state != NULL)
		{
			const iw3_item* const it = iw3_listing_find_path(&st->view_state->listing, path);
			if (it != NULL)
			{
				disp->is_one = true;
				disp->item1_key = it->key;
			}
		}
	}

	clear_c64_ui();
	s_media.c64_is_cart = iw3_is_c64_cartridge(sys_path_extension(path));
	if (s_media.c64_is_cart)
	{
		iw3_c64_cartridge_init(&s_media.c64_cart, disp);
	}
	else
	{
		iw3_c64_disk_init(&s_media.c64_disk, disp, iw3_items_textures());
		s_media.c64_disk_init = true;
	}
	iw3_c64_screen_init(&s_media.c64_screen, disp, false);
}

static void preview_release(void* block)
{
	iw3_preview_job* job = block;
	iw3_array_free(&job->bytes);
	iw3_archive_clear(&job->browser);
	iw3_array_free(&job->directory);
	iw3_array_free(&job->entries);
	iw3_document_text_free(&job->decoded);
	dd_free(iw3_alloc(), job, sizeof *job);
}

static void preview_caption(iw3_items_view_block* b, dd_string path, const char* detail)
{
	const dd_string name = sys_path_file_name(path);
	snprintf(b->doc_caption, sizeof b->doc_caption, "%s%s%.*s", detail, *detail ? " - " : "", (int)name.len, name.p);
	ui_update(&b->view, ID_DOC_TITLE);
}

static dd_status preview_mode(iw3_items_view_block* b, uint32_t mode)
{
	const txt_language lang = s_media.decoded.language;
	ui_show(&b->view, ID_DOC_BACK, s_media.inside_zip || s_media.browser.folder.len != 0);
	ui_show(&b->view, ID_DOC_TEXT, s_media.doc_buf != NULL);
	ui_show(&b->view, ID_DOC_HEX, s_media.doc_bytes.count != 0);
	ui_show(&b->view, ID_DOC_WRAP, mode == 1);
	ui_show(&b->view, ID_DOC_RENDER, s_media.csv.columns || (s_media.doc_buf != NULL && lang == TXT_LANG_MARKDOWN));
	b->below_switch.shown = mode;
	s_media.doc_is_text = mode == 1 || mode == 4 || (mode == 3 && s_media.csv.columns);
	s_media.doc_is_hex = mode == 2;
	ui_update(&b->view, ID_BELOW_SWITCH);
	if (mode == 1)
	{
		return ui_bind_document(&b->view, ID_BELOW_CODE,
		                        (ui_document){.buffer = s_media.doc_buf,
		                                      .language = (uint32_t)lang,
		                                      .flags = UI_DOC_NAVIGATE | (s_media.wrap ? UI_DOC_WRAP : 0u) |
		                                               (lang != TXT_LANG_PLAIN ? UI_DOC_NUMBERS : 0u),
		                                      .generation = ++s_media.doc_gen});
	}
	if (mode == 2)
	{
		return ui_bind_bytes(&b->view, ID_BELOW_HEX,
		                     (ui_bytes){.bytes = dd_slice_u8_make(s_media.doc_bytes.p, s_media.doc_bytes.count),
		                                .row = iw3_preview_hex_row(b->below_section.control.bounds.width),
		                                .generation = ++s_media.doc_gen});
	}
	if (mode == 3)
	{
		if (s_media.csv.columns) return ui_bind(&b->view, ID_BELOW_LIST, iw3_csv_binding(&s_media.csv));
		return iw3_archive_bind(&s_media.browser, &b->view, ID_BELOW_LIST);
	}
	if (mode == 4) return ui_bind_text(&b->view, ID_DOC_MARKDOWN, s_media.decoded.text, ++s_media.doc_gen);
	return DD_OK;
}

static void preview_ready(void* block)
{
	iw3_preview_job* job = block;
	iw3_view_items_state* st = iw3_items_state();
	iw3_items_view_block* b = &st->block;
	if (job->generation != preview_generation || !dd_string_eq(st->displayed_path, job->path) ||
	    !ui_view_shown(&b->view))
	{
		preview_release(job);
		return;
	}
	iw3_array_free(&s_media.doc_bytes);
	s_media.doc_bytes = job->bytes;
	job->bytes = (iw3_array){0};
	const size_t count = s_media.doc_bytes.count;
	dd_status status = job->status;
	if (job->commodore && count && status == DD_OK)
	{
		retro_load_commodore(st, job->path);
		iw3_items_rebuild_layout(st->view_state);
		ui_update(&b->view, ID_MEDIA_MONITOR);
		preview_release(job);
		return;
	}
	uint32_t mode = count && !job->commodore ? 2u : 0u;
	char detail[96] = {0};
	if (status != DD_OK)
	{
		snprintf(detail, sizeof detail, "%s",
		         status == DD_LIMIT || status == DD_UNSUPPORTED ? "Unsupported or too large" : "Cannot read preview");
	}
	else if (job->zip)
	{
		s_media.entries = job->entries;
		s_media.browser = job->browser;
		job->browser = (iw3_archive_browser){0};
		s_media.zip_directory = job->directory;
		job->entries = job->directory = (iw3_array){0};
		mode = s_media.entries.count ? 3u : 0u;
		if (mode) snprintf(detail, sizeof detail, "%zu entries", s_media.entries.count);
		else snprintf(detail, sizeof detail, "Empty archive");
	}
	else if (count == 0) snprintf(detail, sizeof detail, "Empty file");
	else if (iw3_document_text_is_text(&job->decoded))
	{
		s_media.decoded = job->decoded;
		job->decoded = (iw3_document_text){0};
		const txt_buffer_config cfg = {.alloc = iw3_alloc()};
		status = txt_buffer_create(&cfg, iw3_alloc(), &s_media.doc_buf);
		if (status == DD_OK) status = txt_buffer_set_text(s_media.doc_buf, s_media.decoded.text);
		if (status == DD_OK)
		{
			s_media.wrap = s_media.decoded.language == TXT_LANG_PLAIN;
			mode = s_media.decoded.language == TXT_LANG_MARKDOWN ? 4u : 1u;
			if (s_media.decoded.csv)
			{
				const dd_status parsed = iw3_csv_build(&s_media.csv, &s_media.decoded);
				if (parsed == DD_OK && s_media.csv.columns) mode = 3;
				if (parsed != DD_OK) iw3_log(iw3_cs("CSV shown as source"), dd_status_name(parsed));
			}
		}
		else snprintf(detail, sizeof detail, "Cannot display text");
	}
	if (job->size > count && !detail[0])
		snprintf(detail, sizeof detail, "First %zu of %" PRIu64 " bytes", count, job->size);
	if (preview_mode(b, mode) != DD_OK) snprintf(detail, sizeof detail, "Cannot display preview");
	preview_caption(b, job->member.key ? job->member.name : job->path, detail);
	iw3_items_rebuild_layout(st->view_state);
	preview_release(job);
}

static void preview_read(void* block)
{
	iw3_preview_job* job = block;
	sys_file file;
	const sys_open_mode options = {SYS_ACCESS_READ, SYS_OPEN_EXISTING, SYS_SHARE_ALL, 0, true};
	job->status = sys_file_open(job->path, options, &file, NULL);
	if (job->status == DD_OK)
	{
		job->status = sys_file_size(&file, &job->size, NULL);
		const size_t limit = job->commodore ? 1024u * 1024u : 256u * 1024u;
		if (job->commodore && job->size > limit) job->status = DD_LIMIT;
		if (job->status == DD_OK && job->member.key) job->status = read_zip_member(&file, job);
		else if (job->status == DD_OK)
			job->status = read_preview_range(&file, 0, job->size < limit ? (size_t)job->size : limit, &job->bytes);
		if (job->status == DD_OK && job->zip) job->status = read_zip_directory(&file, job);
		sys_file_close(&file);
	}
	if (job->status == DD_OK && !job->commodore && !job->zip)
		job->status = iw3_decode_document(iw3_array_bytes(&job->bytes),
		                                  sys_path_extension(job->member.key ? job->member.name : job->path), true,
		                                  &job->decoded);
	const dd_status posted = iw3_ui_post_owned(preview_ready, job, preview_release);
	if (posted != DD_OK) iw3_log(iw3_cs("preview delivery"), dd_status_name(posted));
}

static void request_preview(iw3_view_items_state* st, bool commodore, const iw3_directory_entry* member)
{
	const dd_string path = st->displayed_path;
	(void)preview_mode(&st->block, 0);
	preview_caption(&st->block, path, "Loading...");
	iw3_preview_job* job = dd_alloc(iw3_alloc(), sizeof *job);
	if (job != NULL)
	{
		*job = (iw3_preview_job){.generation = preview_generation,
		                         .path = path,
		                         .commodore = commodore,
		                         .zip = member == NULL && iw3_text_ieq(sys_path_extension(path), iw3_cs(".zip"))};
		if (member != NULL)
		{
			if (member->name.len > sizeof job->name)
			{
				preview_release(job);
				preview_caption(&st->block, path, "Member name too long");
				return;
			}
			job->member = *member;
			memcpy(job->name, member->name.p, member->name.len);
			job->member.name = dd_string_make((const uint8_t*)job->name, member->name.len);
		}
		if (iw3_async_post_owned(IW3_QUEUE_IMAGE, preview_read, job, preview_release) == DD_OK) return;
	}
	preview_caption(&st->block, path, "Cannot load preview");
}

void iw3_items_show_retro(iw3_view_state* s)
{
	iw3_view_items_state* st = iw3_items_state();
	ensure_monitors_init();
	iw3_display_state* const disp = current_display(s);
	const iw3_retro_preview kind = iw3_retro_preview_of(st->displayed_path, st->displayed_kind);
	if (kind != s_media.retro_kind || !iw3_text_ieq(s_media.retro_path, st->displayed_path))
	{
		if (disp != NULL && disp->c64 != NULL)
		{
			iw3_view_state_stop_c64(s != NULL ? s : iw3_view_state_instance());
			st->holding_screen = false;
		}
		clear_c64_ui();
		retro_clear_below(st);
		s_media.retro_kind = kind;
		s_media.expand_pressed = false;
		s_media.retro_path = st->displayed_path;
		if (kind == IW3_PREVIEW_COMMODORE || kind == IW3_PREVIEW_DOCUMENT)
		{
			request_preview(st, kind == IW3_PREVIEW_COMMODORE, NULL);
		}
	}
	if (kind == IW3_PREVIEW_SID)
	{
		iw3_retro_show_tune(st->displayed_path, 0);
		sync_display_retro(s);
		iw3_sid_monitor_tune_changed(&s_media.sid_monitor, &st->block.view);
	}
	else if (kind == IW3_PREVIEW_TRACKER)
	{
		iw3_retro_show_tune(st->displayed_path, 0);
		sync_display_retro(s);
		iw3_tracker_monitor_tune_changed(&s_media.tracker_monitor, &st->block.view);
	}
	else
	{
		iw3_retro_forget_tune();
		sync_display_retro(s);
	}

	if (ui_view_shown(&st->block.view))
	{
		const bool show_below = (kind == IW3_PREVIEW_DOCUMENT) && s != NULL && s->selected.items.count == 1;
		ui_show(&st->block.view, ID_BELOW_SECTION, show_below);
	}
}

bool iw3_items_retro_in_place(const iw3_view_items_state* st)
{
	if (st == NULL || st->view_state == NULL)
	{
		return false;
	}
	if (iw3_items_collage_active(st->view_state) || iw3_items_comparison_active(st->view_state))
	{
		return false;
	}
	return (s_media.retro_kind == IW3_PREVIEW_COMMODORE && (s_media.c64_is_cart || s_media.c64_disk_init)) ||
	       s_media.retro_kind == IW3_PREVIEW_SID || s_media.retro_kind == IW3_PREVIEW_TRACKER;
}

static bool monitor_needs_space(void)
{
	return (s_media.retro_kind == IW3_PREVIEW_SID && !s_media.sid_monitor.drawn.fits) ||
	       (s_media.retro_kind == IW3_PREVIEW_TRACKER && s_media.tracker_monitor.too_small);
}

void iw3_items_paint_retro(const ui_paint_event* p, const iw3_view_items_state* st, ld_rectf bounds)
{
	if (p == NULL || st == NULL)
	{
		return;
	}
	ensure_monitors_init();
	if (s_media.retro_kind == IW3_PREVIEW_SID || s_media.retro_kind == IW3_PREVIEW_TRACKER)
	{
		ui_paint_event paint = *p;
		if (st->fullscreen_overlay)
		{
			const ui_control* panels[] = {&st->block.fullscreen_left_ground.control,
			                              &st->block.fullscreen_centre_ground.control,
			                              &st->block.fullscreen_strip.control};
			for (size_t i = 0; i < sizeof panels / sizeof panels[0]; ++i)
			{
				if ((panels[i]->live & UI_SHOWN) != 0 && panels[i]->bounds.height > 0)
				{
					const float room = panels[i]->bounds.y - bounds.y;
					const int32_t bottom = paint.pixels.top + iw3_round_i32((double)room * (double)paint.scale);
					paint.pixels.bottom = iw3_min_i32(paint.pixels.bottom, iw3_max_i32(paint.pixels.top, bottom));
				}
			}
		}
		if (s_media.retro_kind == IW3_PREVIEW_SID)
		{
			iw3_sid_monitor_paint(&s_media.sid_monitor, &iw3_items_state()->block.view, &paint);
		}
		else
		{
			iw3_tracker_monitor_paint(&s_media.tracker_monitor, &iw3_items_state()->block.view, &paint);
		}
	}
	else if (s_media.retro_kind == IW3_PREVIEW_COMMODORE)
	{
		iw3_display_state* const disp = current_display(st->view_state);
		s_media.c64_monitor_bounds = p->pixels;
		if (disp != NULL && disp->c64 != NULL)
		{
			const float scale = p->scale > 0.0f ? p->scale : 1.0f;
			const int32_t ctrl_h = iw3_round_i32(36.0 * (double)scale);
			const int32_t total_h = p->pixels.bottom - p->pixels.top;
			const int32_t pic_h = total_h > ctrl_h + 16 ? total_h - ctrl_h : total_h;
			const ld_rect pic_area = {p->pixels.left, p->pixels.top, p->pixels.right, p->pixels.top + pic_h};
			draw_list_fill_rect(p->rec, pic_area, draw_color_from_color32(0xFF000000u));

			const uint64_t pic_num = c64_session_picture_number(disp->c64);
			if (pic_num != 0 && (pic_num != s_media.c64_frame || s_media.c64_tex.generation == 0))
			{
				dd_image_slice dst = {
					.format = DD_PIXEL_BGRX8,
					.width = C64_FRAME_WIDTH,
					.height = C64_FRAME_HEIGHT,
					.pixels = (uint8_t*)s_media.c64_screen.pixels,
					.stride = C64_FRAME_WIDTH * 4,
				};
				uint64_t read_num = 0;
				if (c64_session_read_picture(disp->c64, dst, &read_num) == DD_OK)
				{
					draw_textures* const textures = iw3_items_textures();
					if (textures != NULL)
					{
						free_c64_tex();
						const dd_image_view view = {
							.format = DD_PIXEL_BGRX8,
							.width = C64_FRAME_WIDTH,
							.height = C64_FRAME_HEIGHT,
							.pixels = (const uint8_t*)s_media.c64_screen.pixels,
							.stride = C64_FRAME_WIDTH * 4,
						};
						if (draw_textures_put(textures, view, &s_media.c64_tex) == DD_OK)
						{
							s_media.c64_frame = read_num;
						}
					}
				}
			}

			if (s_media.c64_tex.generation != 0)
			{
				const ld_size avail = {pic_area.right - pic_area.left, pic_area.bottom - pic_area.top};
				bool whole = false;
				const ld_size fit = iw3_fit_c64_picture(avail, &whole);
				const int32_t dx = pic_area.left + (avail.width - fit.width) / 2;
				const int32_t dy = pic_area.top + (avail.height - fit.height) / 2;
				const ld_rect dst_rect = {dx, dy, dx + fit.width, dy + fit.height};
				draw_list_image(p->rec, s_media.c64_tex, dst_rect, (ld_rect){0}, 0, 1.0f,
				                whole ? DRAW_SAMPLER_POINT : DRAW_SAMPLER_BILINEAR);
			}

			ui_paint_event ctrl_p = *p;
			ctrl_p.pixels = (ld_rect){p->pixels.left, p->pixels.top + pic_h, p->pixels.right, p->pixels.bottom};
			iw3_c64_screen_paint_controls(&s_media.c64_screen, &ctrl_p);
		}
		else if (s_media.c64_is_cart)
		{
			iw3_c64_cartridge_paint(&s_media.c64_cart, p);
		}
		else if (s_media.c64_disk_init)
		{
			iw3_c64_disk_paint(&s_media.c64_disk, p);
		}
	}
}

void iw3_items_paint_media_preview(const ui_paint_event* p, const iw3_view_state* s)
{
	(void)s;
	iw3_view_items_state* st = iw3_items_state();
	if (p == NULL)
	{
		return;
	}
	ensure_monitors_init();
	if (s_media.retro_kind == IW3_PREVIEW_SID || s_media.retro_kind == IW3_PREVIEW_TRACKER)
	{
		const iw3_playback_status* ps = s_media.player != NULL ? iw3_av_player_status(s_media.player) : NULL;
		if (ps == NULL || ps->state != IW3_PLAYBACK_ERROR)
		{
			iw3_items_paint_retro(p, st, st->block.media_monitor.control.bounds);
			if (monitor_needs_space())
			{
				iw3_monitor_colors colors;
				iw3_monitor_colors_resolve(iw3_ui_app()->theme, &colors);
				if (s != NULL && s->is_full_screen)
				{
					iw3_monitor_draw_icon(p, iw3_monitor_font_icon(p->text, p->scale), IW3_ICON_FULLSCREEN_EXIT,
					                      p->pixels, colors.accent_light);
				}
				else
				{
					iw3_monitor_draw_text(p, iw3_monitor_font_dialog(p->text, p->scale), DRAW_TEXT_SINGLE_LINE_CENTRE,
					                      iw3_cs("Full screen"), p->pixels, colors.accent_light,
					                      (draw_highlight_view){0});
				}
			}
			return;
		}
	}
	if (st->displayed_kind == IW3_ITEM_AUDIO)
	{
		iw3_music_visualizer_paint(&s_media.spectrum, p, st->fullscreen_overlay);
	}
}

void iw3_items_tick_retro(iw3_view_state* s)
{
	iw3_view_items_state* st = iw3_items_state();
	iw3_av_visualizer_frame frame = {0};
	if (st->displayed_kind == IW3_ITEM_AUDIO && iw3_items_media_preview(st) && s_media.player != NULL &&
	    s_media.retro_kind != IW3_PREVIEW_SID && s_media.retro_kind != IW3_PREVIEW_TRACKER)
	{
		(void)iw3_av_player_visualizer_step(s_media.player, (double)iw3_now_ms() / 1000.0, &frame);
		iw3_items_publish_spectrum(iw3_av_player_path(s_media.player), &frame);
	}
	else
	{
		set_spectrum(iw3_string_empty(), &quiet_spectrum);
	}
	if (s_media.player != NULL && iw3_items_media_preview(st))
	{
		char sub_buf[IW3_LINE_CAP];
		const dd_string sub = iw3_av_player_subtitle(s_media.player, dd_slice_of(sub_buf, sizeof sub_buf));
		const dd_string cur = iw3_text_of(dd_view_of(st->shown_subtitle, sizeof st->shown_subtitle));
		const bool bitmaps_changed = update_bitmap_captions();
		if (bitmaps_changed || sub.len != cur.len || (sub.len > 0 && memcmp(sub.p, cur.p, sub.len) != 0))
		{
			(void)iw3_text_copy(dd_slice_of(st->shown_subtitle, sizeof st->shown_subtitle), sub);
			ui_update(&st->block.view, ID_MEDIA_VIDEO);
			ui_update(&st->block.view, ID_FULLSCREEN_VIDEO);
		}
	}
	if (st->slideshow)
	{
		iw3_items_step_slideshow(s);
	}
	else
	{
		follow_playback(s);
	}

	if (s_media.retro_kind == IW3_PREVIEW_SID || s_media.retro_kind == IW3_PREVIEW_TRACKER)
	{
		sync_display_retro(s);
	}
	iw3_display_state* const disp = current_display(s);
	if (disp != NULL && disp->c64 != NULL && ui_view_shown(&st->block.view))
	{
		st->holding_screen = c64_session_state(disp->c64) != C64_SESSION_FAILED;
		const uint64_t pic_num = c64_session_picture_number(disp->c64);
		if (pic_num != s_media.c64_frame)
		{
			ui_update(&st->block.view, ID_MEDIA_MONITOR);
		}
	}
	else if (st->holding_screen)
	{
		st->holding_screen = false;
	}
}

bool iw3_view_items_machine_key(uint16_t key, uint16_t mods)
{
	iw3_display_state* const disp = current_display(iw3_items_state()->view_state);
	if (disp == NULL || disp->c64 == NULL || (mods & UI_MOD_ALT) != 0)
	{
		return false;
	}
	if (c64_session_state(disp->c64) == C64_SESSION_FAILED)
	{
		return false;
	}
	return c64_host_keys_press(&disp->c64_keyboard, disp->c64, key, false);
}

bool iw3_view_items_machine_running(void)
{
	iw3_display_state* const disp = current_display(iw3_items_state()->view_state);
	if (disp == NULL || disp->c64 == NULL)
	{
		return false;
	}
	return c64_session_state(disp->c64) == C64_SESSION_RUNNING;
}

void iw3_view_items_choose_sid_song(int32_t song)
{
	iw3_view_items_state* st = iw3_items_state();
	if (s_media.retro_kind != IW3_PREVIEW_SID || st->displayed_path.len == 0)
	{
		return;
	}
	iw3_retro_show_tune(st->displayed_path, song);
	iw3_sid_monitor_tune_changed(&s_media.sid_monitor, &st->block.view);
	if (s_media.player != NULL)
	{
		iw3_av_player_close(s_media.player);
	}
	iw3_items_open_player(st->view_state, true);
}

void iw3_view_items_start_c64(size_t row)
{
	iw3_view_items_state* st = iw3_items_state();
	iw3_view_state* const vs = st->view_state != NULL ? st->view_state : iw3_view_state_instance();
	if (s_media.retro_kind != IW3_PREVIEW_COMMODORE || vs == NULL)
	{
		return;
	}
	iw3_view_state_start_c64(vs, row);
	iw3_display_state* const disp = current_display(vs);
	if (disp != NULL && disp->c64 != NULL)
	{
		st->holding_screen = true;
		if (ui_view_shown(&st->block.view))
		{
			ui_update(&st->block.view, ID_MEDIA_MONITOR);
		}
	}
}

void iw3_view_items_stop_c64(void)
{
	iw3_view_items_state* st = iw3_items_state();
	iw3_view_state* const vs = st->view_state != NULL ? st->view_state : iw3_view_state_instance();
	iw3_view_state_stop_c64(vs);
	free_c64_tex();
	st->holding_screen = false;
	if (ui_view_shown(&st->block.view) && s_media.retro_kind == IW3_PREVIEW_COMMODORE)
	{
		ui_update(&st->block.view, ID_MEDIA_MONITOR);
	}
}

bool iw3_view_items_holding_screen(void)
{
	return iw3_items_state()->holding_screen;
}

size_t iw3_view_items_retro_rows(void)
{
	return s_media.c64_is_cart ? 1u : s_media.c64_disk_init ? (size_t)s_media.c64_disk.rows : 0u;
}

uint64_t iw3_view_items_retro_pictures(void)
{
	iw3_display_state* const disp = current_display(iw3_items_state()->view_state);
	return (disp != NULL && disp->c64 != NULL) ? c64_session_picture_number(disp->c64) : 0;
}

bool iw3_view_items_retro_is_text(void)
{
	return s_media.doc_is_text;
}

bool iw3_view_items_retro_is_hex(void)
{
	return s_media.doc_is_hex;
}

bool iw3_view_items_claims_key(uint16_t key, uint16_t mods)
{
	const iw3_view_items_state* st = iw3_items_state();
	if (iw3_view_items_machine_running())
	{
		return true;
	}
	const bool plain = (mods & (UI_MOD_CTRL | UI_MOD_SHIFT | UI_MOD_ALT)) == 0;
	return st->temporary_zoom && key == UI_KEY_SPACE && plain;
}

/* ---- Background metadata & verbose metadata (ImageCanvasProperties.cpp) -------------------------------------- */

static const iw3_item_metadata* cached_metadata(dd_string path)
{
	if (path.len == 0)
	{
		return NULL;
	}
	for (size_t i = 0; i < s_media.metadata_cache.count; ++i)
	{
		iw3_cached_metadata* e = (iw3_cached_metadata*)iw3_array_at(&s_media.metadata_cache, i);
		if (iw3_text_ieq(e->path, path))
		{
			e->last_used = ++s_media.cache_clock;
			return &e->md;
		}
	}
	return NULL;
}

dd_string iw3_view_items_presentation_caption(const iw3_item* item, dd_slice_u8 out)
{
	return iw3_other_screen_caption(item, item != NULL ? cached_metadata(item->path) : NULL, out);
}

static void store_metadata(dd_string path, const iw3_item_metadata* md)
{
	if (path.len == 0 || md == NULL)
	{
		return;
	}
	if (s_media.metadata_cache.stride == 0)
	{
		iw3_array_init(&s_media.metadata_cache, sizeof(iw3_cached_metadata));
	}
	for (size_t i = 0; i < s_media.metadata_cache.count; ++i)
	{
		iw3_cached_metadata* e = (iw3_cached_metadata*)iw3_array_at(&s_media.metadata_cache, i);
		if (iw3_text_ieq(e->path, path))
		{
			e->md = *md;
			e->last_used = ++s_media.cache_clock;
			return;
		}
	}
	if (s_media.metadata_cache.count >= IW3_MAX_METADATA_CACHE)
	{
		size_t victim = 0;
		uint64_t oldest = UINT64_MAX;
		for (size_t i = 0; i < s_media.metadata_cache.count; ++i)
		{
			const iw3_cached_metadata* e = (const iw3_cached_metadata*)iw3_array_at(&s_media.metadata_cache, i);
			if (e->last_used < oldest)
			{
				oldest = e->last_used;
				victim = i;
			}
		}
		iw3_array_remove(&s_media.metadata_cache, victim);
	}
	iw3_cached_metadata* slot = (iw3_cached_metadata*)iw3_array_push(&s_media.metadata_cache);
	if (slot != NULL)
	{
		slot->path = iw3_intern(path);
		slot->md = *md;
		slot->last_used = ++s_media.cache_clock;
	}
}

void iw3_view_items_set_test_metadata(dd_string path, const iw3_item_metadata* md)
{
	store_metadata(path, md);
}

static const iw3_verbose_info* cached_verbose(dd_string path)
{
	if (path.len == 0)
	{
		return NULL;
	}
	for (size_t i = 0; i < s_media.verbose_cache.count; ++i)
	{
		iw3_cached_verbose* e = (iw3_cached_verbose*)iw3_array_at(&s_media.verbose_cache, i);
		if (iw3_text_ieq(e->path, path))
		{
			e->last_used = ++s_media.cache_clock;
			return &e->info;
		}
	}
	return NULL;
}

static void sync_verbose_rows(iw3_view_items_state* st, dd_string path, const iw3_verbose_info* info);

static void discard_verbose(iw3_cached_verbose* entry)
{
	iw3_view_items_state* st = iw3_items_state();
	if (iw3_text_ieq(entry->path, s_media.verbose_path) && ui_view_shown(&st->block.view))
		sync_verbose_rows(st, iw3_string_empty(), NULL);
	iw3_verbose_info_free(&entry->info);
}

static void store_verbose(dd_string path, iw3_verbose_info* info)
{
	if (path.len == 0 || info == NULL)
	{
		return;
	}
	if (s_media.verbose_cache.stride == 0)
	{
		iw3_array_init(&s_media.verbose_cache, sizeof(iw3_cached_verbose));
	}
	for (size_t i = 0; i < s_media.verbose_cache.count; ++i)
	{
		iw3_cached_verbose* e = (iw3_cached_verbose*)iw3_array_at(&s_media.verbose_cache, i);
		if (iw3_text_ieq(e->path, path))
		{
			discard_verbose(e);
			e->info = *info;
			memset(info, 0, sizeof *info);
			e->last_used = ++s_media.cache_clock;
			return;
		}
	}
	if (s_media.verbose_cache.count >= IW3_MAX_VERBOSE_CACHE)
	{
		size_t victim = 0;
		uint64_t oldest = UINT64_MAX;
		for (size_t i = 0; i < s_media.verbose_cache.count; ++i)
		{
			const iw3_cached_verbose* e = (const iw3_cached_verbose*)iw3_array_at(&s_media.verbose_cache, i);
			if (e->last_used < oldest)
			{
				oldest = e->last_used;
				victim = i;
			}
		}
		iw3_cached_verbose* v = (iw3_cached_verbose*)iw3_array_at(&s_media.verbose_cache, victim);
		discard_verbose(v);
		iw3_array_remove(&s_media.verbose_cache, victim);
	}
	iw3_cached_verbose* slot = (iw3_cached_verbose*)iw3_array_push(&s_media.verbose_cache);
	if (slot != NULL)
	{
		slot->path = iw3_intern(path);
		slot->info = *info;
		memset(info, 0, sizeof *info);
		slot->last_used = ++s_media.cache_clock;
	}
}

static void metadata_job_free(void* block)
{
	iw3_metadata_job* job = block;
	if (job == NULL)
	{
		return;
	}
	iw3_array_free(&job->paths);
	iw3_array_free(&job->values);
	dd_free(iw3_alloc(), job, sizeof *job);
}

static void pump_metadata(iw3_metadata_job* job);

static void discard_metadata_done(dd_view_u8 payload)
{
	void* job = NULL;
	if (payload.len == sizeof job)
	{
		memcpy(&job, payload.p, sizeof job);
	}
	if (job != NULL)
	{
		metadata_job_free(job);
	}
}

static void metadata_done(dd_view_u8 payload);
static const iw3_disposable_task metadata_done_task = {metadata_done, discard_metadata_done};

static void metadata_done(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_metadata_job*))
	{
		return;
	}
	iw3_metadata_job* job = NULL;
	memcpy(&job, payload.p, sizeof job);
	if (job == NULL)
	{
		return;
	}
	iw3_view_items_state* st = iw3_items_state();
	if (job->generation != st->metadata_generation)
	{
		metadata_job_free(job);
		return;
	}
	pump_metadata(job);
}

static void metadata_worker(void* block)
{
	iw3_metadata_job* job = block;
	const size_t end = iw3_min_size(job->offset + 8, job->paths.count);
	for (; job->offset < end; ++job->offset)
	{
		if (iw3_async_exiting())
		{
			break;
		}
		const dd_string* path = (const dd_string*)iw3_array_at(&job->paths, job->offset);
		iw3_item_metadata md = iw3_read_metadata(*path);
		if (md.color_profile.len == 0)
		{
			char prof[256];
			const dd_string pstr = iw3_read_colour_profile(*path, dd_slice_of(prof, sizeof prof));
			if (pstr.len > 0)
			{
				md.color_profile = iw3_intern(pstr);
			}
		}
		iw3_item_metadata* dst = (iw3_item_metadata*)iw3_array_push(&job->values);
		if (dst != NULL)
		{
			*dst = md;
		}
	}
	if (iw3_ui_post_disposable(&metadata_done_task, IW3_PAYLOAD(job)) != DD_OK)
	{
		metadata_job_free(job);
	}
}

static void pump_metadata(iw3_metadata_job* job)
{
	iw3_view_items_state* st = iw3_items_state();
	if (job->generation != st->metadata_generation)
	{
		metadata_job_free(job);
		return;
	}
	if (job->offset >= job->paths.count)
	{
		const size_t n = iw3_min_size(job->paths.count, job->values.count);
		for (size_t i = 0; i < n; ++i)
		{
			const dd_string* p = (const dd_string*)iw3_array_at(&job->paths, i);
			const iw3_item_metadata* md = (const iw3_item_metadata*)iw3_array_at(&job->values, i);
			store_metadata(*p, md);
		}
		iw3_items_rebuild_selection_stack(st->view_state);
		iw3_items_update_transport(st->view_state);
		iw3_items_rebuild_layout(st->view_state);
		metadata_job_free(job);
		return;
	}
	(void)iw3_async_post_owned(IW3_QUEUE_METADATA, metadata_worker, job, metadata_job_free);
}

static void queue_metadata(iw3_view_state* s, iw3_array paths, bool aggregate, size_t selection_count)
{
	(void)s;
	iw3_view_items_state* st = iw3_items_state();
	const uint64_t gen = ++st->metadata_generation;
	if (paths.count == 0)
	{
		iw3_array_free(&paths);
		return;
	}
	iw3_metadata_job* job = (iw3_metadata_job*)dd_alloc(iw3_alloc(), sizeof *job);
	if (job == NULL)
	{
		iw3_array_free(&paths);
		return;
	}
	memset(job, 0, sizeof *job);
	job->generation = gen;
	job->paths = paths;
	iw3_array_init(&job->values, sizeof(iw3_item_metadata));
	job->aggregate = aggregate;
	job->selection_count = selection_count;
	pump_metadata(job);
}

static void verbose_job_free(void* block)
{
	iw3_verbose_job* job = block;
	iw3_verbose_info_free(&job->info);
	dd_free(iw3_alloc(), job, sizeof *job);
}

static void discard_verbose_done(dd_view_u8 payload)
{
	void* job = NULL;
	if (payload.len == sizeof job)
	{
		memcpy(&job, payload.p, sizeof job);
	}
	if (job != NULL)
	{
		verbose_job_free(job);
	}
}

static void verbose_done(dd_view_u8 payload);
static const iw3_disposable_task verbose_done_task = {verbose_done, discard_verbose_done};

static void verbose_done(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_verbose_job*))
	{
		return;
	}
	iw3_verbose_job* job = NULL;
	memcpy(&job, payload.p, sizeof job);
	if (job == NULL)
	{
		return;
	}
	iw3_view_items_state* st = iw3_items_state();
	if (job->generation == st->verbose_generation)
	{
		store_verbose(job->path, &job->info);
		iw3_items_rebuild_selection_stack(st->view_state);
		iw3_items_rebuild_layout(st->view_state);
	}
	verbose_job_free(job);
}

static void verbose_worker(void* block)
{
	iw3_verbose_job* job = block;
	if (!iw3_async_exiting())
	{
		iw3_verbose_inspect(job->path, NULL, 0, &job->info);
	}
	if (iw3_ui_post_disposable(&verbose_done_task, IW3_PAYLOAD(job)) != DD_OK)
	{
		verbose_job_free(job);
	}
}

static void queue_verbose_metadata(iw3_view_state* s, dd_string path)
{
	(void)s;
	if (path.len == 0 || cached_verbose(path) != NULL)
	{
		return;
	}
	iw3_view_items_state* st = iw3_items_state();
	iw3_verbose_job* job = (iw3_verbose_job*)dd_alloc(iw3_alloc(), sizeof *job);
	if (job == NULL)
	{
		return;
	}
	memset(job, 0, sizeof *job);
	job->generation = ++st->verbose_generation;
	job->path = iw3_intern(path);
	iw3_verbose_info_init(&job->info);
	(void)iw3_async_post_owned(IW3_QUEUE_METADATA, verbose_worker, job, verbose_job_free);
}

/* ---- Comparison equality ------------------------------------------------------------------------------------- */

void iw3_items_update_compare_pixel_equality(iw3_view_state* s)
{
	iw3_view_items_state* st = iw3_items_state();
	if (!iw3_items_comparison_active(s) || st->compare_equality == IW3_COMPARE_EQUALITY_IDENTICAL)
	{
		return;
	}
	const iw3_image* primary = iw3_items_displayed_image(st);
	if (primary == NULL || st->comparison_image == NULL)
	{
		return;
	}
	bool same_pixels = false;
	const dd_image_view a = iw3_image_view(primary);
	const dd_image_view b = iw3_image_view(st->comparison_image);
	if (a.width == b.width && a.height == b.height && a.stride == b.stride && a.stride > 0 && a.height > 0)
	{
		const size_t bytes = (size_t)a.stride * (size_t)a.height;
		same_pixels = memcmp(a.pixels, b.pixels, bytes) == 0;
	}
	const iw3_compare_equality next = same_pixels ? IW3_COMPARE_EQUALITY_PIXELS_IDENTICAL
	                                              : IW3_COMPARE_EQUALITY_DIFFERENT;
	if (next != st->compare_equality)
	{
		st->compare_equality = next;
		iw3_items_rebuild_selection_stack(s);
		iw3_items_rebuild_layout(s);
	}
}

static void equality_job_free(void* block)
{
	dd_free(iw3_alloc(), block, sizeof(iw3_equality_job));
}

static void discard_equality_done(dd_view_u8 payload)
{
	void* job = NULL;
	if (payload.len == sizeof job)
	{
		memcpy(&job, payload.p, sizeof job);
	}
	if (job != NULL)
	{
		equality_job_free(job);
	}
}

static void equality_done(dd_view_u8 payload);
static const iw3_disposable_task equality_done_task = {equality_done, discard_equality_done};

static void equality_done(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_equality_job*))
	{
		return;
	}
	iw3_equality_job* job = NULL;
	memcpy(&job, payload.p, sizeof job);
	if (job == NULL)
	{
		return;
	}
	iw3_view_items_state* st = iw3_items_state();
	if (job->generation == s_media.compare_equality_gen)
	{
		if (job->identical)
		{
			st->compare_equality = IW3_COMPARE_EQUALITY_IDENTICAL;
			iw3_items_rebuild_selection_stack(st->view_state);
			iw3_items_rebuild_layout(st->view_state);
		}
		else
		{
			iw3_items_update_compare_pixel_equality(st->view_state);
		}
	}
	equality_job_free(job);
}

static void equality_worker(void* block)
{
	iw3_equality_job* job = block;
	if (!iw3_async_exiting())
	{
		sys_file_info i1;
		sys_file_info i2;
		memset(&i1, 0, sizeof i1);
		memset(&i2, 0, sizeof i2);
		if (sys_path_info(job->first, &i1, NULL) == DD_OK && sys_path_info(job->second, &i2, NULL) == DD_OK &&
		    i1.size == i2.size)
		{
			const uint32_t c1 = iw3_file_crc32c(job->first, NULL, 0);
			const uint32_t c2 = iw3_file_crc32c(job->second, NULL, 0);
			job->identical = c1 != 0 && c1 == c2;
		}
	}
	if (iw3_ui_post_disposable(&equality_done_task, IW3_PAYLOAD(job)) != DD_OK)
	{
		equality_job_free(job);
	}
}

static void queue_compare_equality(iw3_view_state* s)
{
	iw3_view_items_state* st = iw3_items_state();
	st->compare_equality = IW3_COMPARE_EQUALITY_UNKNOWN;
	const uint64_t gen = ++s_media.compare_equality_gen;
	const iw3_item* first;
	const iw3_item* second;
	if (!iw3_items_active_pair(s, &first, &second) || !iw3_items_comparison_active(s))
	{
		return;
	}
	const bool size_known = (first->flags & IW3_ITEM_HAS_SIZE) != 0 && (second->flags & IW3_ITEM_HAS_SIZE) != 0;
	if (size_known && first->size != second->size)
	{
		iw3_items_update_compare_pixel_equality(s);
		return;
	}
	iw3_equality_job* job = (iw3_equality_job*)dd_alloc(iw3_alloc(), sizeof *job);
	if (job == NULL)
	{
		return;
	}
	job->generation = gen;
	job->first = first->path;
	job->second = second->path;
	job->identical = false;
	(void)iw3_async_post_owned(IW3_QUEUE_METADATA, equality_worker, job, equality_job_free);
}

/* ---- Selection properties & stack ---------------------------------------------------------------------------- */

static const ui_field sel_prop_fields_local[] =
	{{.use = UI_USE_KEY, .type = UI_TYPE_U64, .at = offsetof(iw3_selection_prop_record, key)},
     {.use = UI_USE_TITLE, .type = UI_TYPE_STRING, .at = offsetof(iw3_selection_prop_record, label)},
     {.use = UI_USE_COLUMN, .type = UI_TYPE_STRING, .at = offsetof(iw3_selection_prop_record, value)},
     {.use = UI_USE_ICON, .type = UI_TYPE_U32, .at = offsetof(iw3_selection_prop_record, icon)},
     {.use = UI_USE_STATE, .type = UI_TYPE_U8, .at = offsetof(iw3_selection_prop_record, ui_state)}};

static void push_prop_row(iw3_view_items_state* st, dd_string label, dd_string value, uint32_t icon)
{
	iw3_selection_prop_record* rec = (iw3_selection_prop_record*)iw3_array_push(&st->sel_props);
	if (rec == NULL)
	{
		return;
	}
	memset(rec, 0, sizeof *rec);
	rec->key = (uint64_t)st->sel_props.count;
	rec->label = iw3_intern(label);
	rec->value = iw3_intern(value);
	rec->icon = icon;
}

static void push_compare_row(iw3_view_items_state* st, dd_string label, dd_string first, dd_string second)
{
	const size_t before = st->sel_props.count;
	push_prop_row(st, label, first, 0);
	if (st->sel_props.count != before)
	{
		iw3_selection_prop_record* row = iw3_array_at(&st->sel_props, before);
		row->other_value = iw3_intern(second);
	}
}

static dd_status add_verbose_row(iw3_view_items_state* st, uint32_t depth, dd_string title, dd_string text,
                                 dd_view_u8 bytes, bool expanded)
{
	iw3_verbose_row* row = iw3_array_push(&st->verbose_rows);
	if (row == NULL)
	{
		return DD_NO_MEMORY;
	}
	uint32_t lines;
	if (!dd_size_to_u32(bytes.len / 4 + (bytes.len % 4 != 0 ? 1u : 0u), &lines))
	{
		return DD_LIMIT;
	}
	if (text.len == 0 && bytes.len != 0)
	{
		char size[48];
		snprintf(size, sizeof size, "%zu bytes", bytes.len);
		text = dd_arena_string(&s_media.verbose_titles, iw3_cs(size));
		if (text.p == NULL) return DD_NO_MEMORY;
	}
	const dd_string copied = dd_arena_string(&s_media.verbose_titles, title);
	if (copied.p == NULL)
	{
		return DD_NO_MEMORY;
	}
	*row = (iw3_verbose_row){.key = st->verbose_rows.count,
	                         .title = copied,
	                         .text = text,
	                         .hex_lines = lines,
	                         .bytes = bytes,
	                         .depth = depth,
	                         .ui_state = expanded ? UI_ITEM_EXPANDED : 0};
	return DD_OK;
}

static dd_status add_verbose_values(iw3_view_items_state* st, const iw3_metadata_kv_list* values, bool open_sections)
{
	for (size_t i = 0; i < values->items.count; ++i)
	{
		const iw3_metadata_kv* kv = iw3_array_at(&values->items, i);
		const uint32_t depth = 1u + (uint32_t)iw3_max_i32(kv->depth, 0);
		const dd_view_u8 raw = kv->detail_kind == IW3_META_DETAIL_BINARY ? kv->detail.binary.bytes : (dd_view_u8){0};
		const bool expanded = kv->open_by_default || (open_sections && kv->container && kv->depth == 0);
		dd_status result = add_verbose_row(st, depth, kv->key, kv->value, raw, expanded);
		if (result != DD_OK)
		{
			return result;
		}
		iw3_verbose_row* row = iw3_array_at(&st->verbose_rows, st->verbose_rows.count - 1);
		if (kv->detail_kind == IW3_META_DETAIL_TEXT)
		{
			row->text = kv->detail.text;
		}
		else if (kv->detail_kind == IW3_META_DETAIL_IMAGE)
		{
			row->image = kv->detail.image;
			if (row->image != NULL)
			{
				row->picture_size = (ld_size){row->image->pixels.width, row->image->pixels.height};
			}
		}
		else if (kv->detail_kind == IW3_META_DETAIL_NUMERIC && kv->detail.numeric.values.len != 0)
		{
			const dd_view_u16 nums = kv->detail.numeric.values;
			const size_t columns = kv->detail.numeric.columns > 0 ? (size_t)kv->detail.numeric.columns : 1;
			size_t capacity;
			if (!dd_mul_size(nums.len, 7, &capacity)) return DD_LIMIT;
			const dd_slice_u8 buf = dd_arena_bytes(&s_media.verbose_titles, capacity);
			if (buf.p == NULL) return DD_NO_MEMORY;
			txt_str_out text = txt_str_out_make(buf);
			for (size_t j = 0; j < nums.len; ++j)
			{
				char value[16];
				snprintf(value, sizeof value, "%u", (unsigned)nums.p[j]);
				txt_str_join(&text, iw3_cs(value), iw3_cs(j % columns == 0 ? "\n" : "  "), false);
			}
			row->text = txt_str_out_text(&text);
		}
	}
	return DD_OK;
}

static void release_verbose_pictures(const iw3_array* rows)
{
	draw_textures* textures = pf_textures();
	for (size_t i = 0; i < rows->count; ++i)
	{
		iw3_verbose_row* row = iw3_array_at(rows, i);
		if (textures != NULL && row->texture.generation != 0)
		{
			draw_textures_remove(textures, row->texture);
			row->texture = (draw_texture_ref){0};
		}
	}
}

static uint32_t verbose_detail(const iw3_array* rows, const ui_event* e, ui_reply* reply)
{
	const uint64_t key = e->type == UI_Q_LINE ? (uint64_t)e->in.value : e->item;
	if (key == 0 || key > rows->count) return UI_DEFAULT;
	iw3_verbose_row* row = iw3_array_at(rows, (size_t)key - 1);
	if (e->type == UI_Q_LINE && e->item < row->hex_lines)
	{
		const size_t offset = (size_t)e->item * 4;
		const size_t remaining = row->bytes.len - offset;
		const dd_view_u8 bytes = dd_view_u8_make(row->bytes.p + offset, remaining < 4 ? remaining : 4);
		uint8_t hex[9];
		size_t len = 0;
		dd_status result = txt_str_to_hex(bytes, false, false, dd_slice_of(hex, sizeof hex), &len);
		if (result == DD_OK) result = ui_reply_text(reply, dd_string_make(hex, len));
		if (result == DD_OK) return UI_ANSWERED;
		iw3_log(iw3_cs("metadata hex"), dd_status_name(result));
	}
	else if (e->type == UI_Q_PICTURE && row->image != NULL && pf_textures() != NULL)
	{
		if (row->texture.generation == 0)
		{
			const dd_status result = draw_textures_put(pf_textures(), iw3_image_view(row->image), &row->texture);
			if (result != DD_OK)
			{
				iw3_log(iw3_cs("metadata picture"), dd_status_name(result));
				return UI_DEFAULT;
			}
		}
		ui_reply_picture(reply, row->texture, row->picture_size);
		return UI_ANSWERED;
	}
	return UI_DEFAULT;
}

static void sync_verbose_rows(iw3_view_items_state* st, dd_string path, const iw3_verbose_info* info)
{
	if (info == NULL) path = iw3_string_empty();
	const void* blocks = info != NULL ? info->blocks.p : NULL;
	const void* streams = info != NULL ? info->streams.p : NULL;
	if (dd_string_eq(path, s_media.verbose_path) && blocks == s_media.verbose_blocks &&
	    streams == s_media.verbose_streams)
	{
		return;
	}
	s_media.verbose_path = path;
	s_media.verbose_blocks = blocks;
	s_media.verbose_streams = streams;
	ui_unbind(&st->block.view, ID_VERBOSE_TREE);
	release_verbose_pictures(&st->verbose_rows);
	if (st->verbose_rows.stride == 0) iw3_array_init(&st->verbose_rows, sizeof(iw3_verbose_row));
	iw3_array_clear(&st->verbose_rows);
	dd_arena_free(&s_media.verbose_titles);
	if (info == NULL)
	{
		return;
	}
	dd_arena_init_growable(&s_media.verbose_titles, iw3_alloc(), 4096);
	dd_status result = DD_OK;
	if (info->streams.count != 0)
		result = add_verbose_row(st, 0, iw3_cs("Streams"), iw3_string_empty(), (dd_view_u8){0}, true);
	for (size_t i = 0; i < info->streams.count && result == DD_OK; ++i)
	{
		const iw3_verbose_stream* stream = iw3_array_at(&info->streams, i);
		const char* type = stream->kind == IW3_VERBOSE_STREAM_VIDEO      ? "Video"
		                   : stream->kind == IW3_VERBOSE_STREAM_AUDIO    ? "Audio"
		                   : stream->kind == IW3_VERBOSE_STREAM_SUBTITLE ? "Subtitle"
		                                                                 : "Data";
		char name[48];
		snprintf(name, sizeof name, "#%d %s", (int)stream->index, type);
		result = add_verbose_row(st, 1, iw3_cs(name), iw3_cs(stream->title), (dd_view_u8){0}, false);
		const char* fields[] = {stream->codec, strlen(stream->fourcc) == 4 ? stream->fourcc : "", stream->format};
		const char* labels[] = {"Codec", "FourCC", "Format"};
		for (size_t j = 0; j < sizeof fields / sizeof fields[0] && result == DD_OK; ++j)
		{
			if (fields[j][0] != '\0')
				result = add_verbose_row(st, 2, iw3_cs(labels[j]), iw3_cs(fields[j]), (dd_view_u8){0}, false);
		}
	}
	for (size_t i = 0; i < info->blocks.count && result == DD_OK; ++i)
	{
		const iw3_verbose_block* block = iw3_array_at(&info->blocks, i);
		if (block->rows.items.count == 0 && block->raw.count == 0 && block->parsed) continue;
		char title[256];
		const dd_string heading = iw3_verbose_format_block_title(block, dd_slice_of(title, sizeof title));
		result = add_verbose_row(st, 0, heading, iw3_string_empty(), (dd_view_u8){0}, true);
		const bool xmp = block->standard == IW3_VERBOSE_XMP;
		if (result == DD_OK) result = add_verbose_values(st, &block->rows, xmp);
		if (result == DD_OK && block->raw.count > 0 && (!xmp || !block->parsed || block->rows.items.count == 0))
			result = add_verbose_row(st, 1, iw3_cs("Raw data"), iw3_string_empty(),
			                         dd_view_of(block->raw.p, block->raw.count), false);
	}
	if (result == DD_OK && st->verbose_rows.count > 0)
	{
		static const ui_field fields[] = {
			{.use = UI_USE_KEY, .type = UI_TYPE_U64, .at = offsetof(iw3_verbose_row, key)},
			{.use = UI_USE_TITLE, .type = UI_TYPE_STRING, .at = offsetof(iw3_verbose_row, title)},
			{.use = UI_USE_COLUMN, .type = UI_TYPE_STRING, .at = offsetof(iw3_verbose_row, text)},
			{.use = UI_USE_BODY, .type = UI_TYPE_U32, .at = offsetof(iw3_verbose_row, hex_lines)},
			{.use = UI_USE_ASPECT, .type = UI_TYPE_WH32, .at = offsetof(iw3_verbose_row, picture_size)},
			{.use = UI_USE_DEPTH, .type = UI_TYPE_U32, .at = offsetof(iw3_verbose_row, depth)},
			{.use = UI_USE_STATE, .type = UI_TYPE_U8, .at = offsetof(iw3_verbose_row, ui_state)},
		};
		result = ui_bind(&st->block.view, ID_VERBOSE_TREE,
		                 (ui_binding){.fields = fields,
		                              .field_count = sizeof fields / sizeof fields[0],
		                              .records = st->verbose_rows.p,
		                              .count = (uint32_t)st->verbose_rows.count,
		                              .stride = sizeof(iw3_verbose_row)});
	}
	if (result != DD_OK)
	{
		iw3_log(iw3_cs("verbose metadata"), dd_status_name(result));
		iw3_array_clear(&st->verbose_rows);
	}
}

static void copy_verbose_metadata(const iw3_view_items_state* st)
{
	iw3_array out;
	iw3_array_init(&out, sizeof(uint8_t));
	dd_status result = DD_OK;
	for (size_t i = 0; i < st->verbose_rows.count && result == DD_OK; ++i)
	{
		const iw3_verbose_row* row = iw3_array_at(&st->verbose_rows, i);
		if (out.count != 0) result = iw3_array_append(&out, dd_string_bytes(iw3_cs("\r\n")));
		for (uint32_t j = 0; j < row->depth && result == DD_OK; ++j)
			result = iw3_array_append(&out, dd_string_bytes(iw3_cs("\t")));
		const dd_string parts[] = {row->title,
		                           row->text.len != 0 && row->title.len != 0 ? iw3_cs(": ") : iw3_string_empty(),
		                           row->text};
		for (size_t j = 0; j < sizeof parts / sizeof parts[0] && result == DD_OK; ++j)
			if (parts[j].len != 0) result = iw3_array_append(&out, dd_string_bytes(parts[j]));
	}
	if (result == DD_OK && out.count != 0)
		result = pf_clipboard_set(&(pf_clip_data){.text = dd_string_make(out.p, out.count)});
	if (result != DD_OK) iw3_log(iw3_cs("copy metadata"), dd_status_name(result));
	iw3_array_free(&out);
}

static bool comparison_columns(const iw3_view_state* s, const iw3_item** a, const iw3_item** b)
{
	if (!iw3_items_comparison_active(s) || !iw3_items_active_pair(s, a, b))
	{
		return false;
	}
	if (iw3_text_ieq(iw3_items_state()->displayed_path, (*b)->path))
	{
		const iw3_item* swap = *a;
		*a = *b;
		*b = swap;
	}
	return true;
}

void iw3_items_rebuild_selection_stack(iw3_view_state* s)
{
	iw3_view_items_state* st = iw3_items_state();
	ui_unbind(&st->block.view, ID_SELECTION_PROPS);
	ui_unbind(&st->block.view, ID_FULLSCREEN_PROPS);
	ui_unbind(&st->block.view, ID_COMPARISON_TABLE);
	if (st->sel_props.stride == 0)
	{
		iw3_array_init(&st->sel_props, sizeof(iw3_selection_prop_record));
	}
	iw3_array_clear(&st->sel_props);

	bool show_compare = false;
	bool show_desc = false;
	bool show_verbose = false;
	st->block.selection_form_title_buf[0] = '\0';
	st->block.desc_body_buf[0] = '\0';
	st->block.desc_urls_buf[0] = '\0';
	s_media.desc_url = (dd_string){NULL, 0};

	const iw3_item* first;
	const iw3_item* second;
	const size_t selected = s != NULL ? s->selected.items.count : 0;
	const iw3_item* one = selected == 1 ? iw3_item_set_at(&s->selected, 0) : NULL;
	const iw3_verbose_info* verbose = NULL;
	if (comparison_columns(s, &first, &second))
	{
		const iw3_folder_item fa = item_to_folder_item(first);
		const iw3_folder_item fb = item_to_folder_item(second);
		iw3_display_compare(&fa, cached_metadata(fa.path), &fb, cached_metadata(fb.path), &s_media.comparison);
		(void)iw3_text_copy(dd_slice_of(st->block.selection_form_title_buf, sizeof st->block.selection_form_title_buf),
		                    iw3_cs("Comparing two files"));
		char name_a[IW3_LINE_CAP];
		char name_b[IW3_LINE_CAP];
		push_compare_row(st, iw3_cs("File"), iw3_display_title_of(&fa, NULL, dd_slice_of(name_a, sizeof name_a)),
		                 iw3_display_title_of(&fb, NULL, dd_slice_of(name_b, sizeof name_b)));
		for (size_t i = 0; i < s_media.comparison.line_count; ++i)
		{
			const iw3_display_compare_line* line = &s_media.comparison.lines[i];
			push_compare_row(st, iw3_cs(line->label), iw3_cs(line->first), iw3_cs(line->second));
		}
		show_compare = true;
		st->block.compare_pin_a.checked = s->pin_item_key == first->key ? 1u : 0u;
		st->block.compare_pin_b.checked = s->pin_item_key == second->key ? 1u : 0u;
		ui_update(&st->block.view, ID_COMPARE_PIN_A);
		ui_update(&st->block.view, ID_COMPARE_PIN_B);
		const char* eq_text = "";
		if (st->compare_equality == IW3_COMPARE_EQUALITY_IDENTICAL)
		{
			eq_text = "Files are identical";
		}
		else if (st->compare_equality == IW3_COMPARE_EQUALITY_PIXELS_IDENTICAL)
		{
			eq_text = "Same image pixels";
		}
		else if (st->compare_equality == IW3_COMPARE_EQUALITY_DIFFERENT)
		{
			eq_text = "Files differ";
		}
		(void)iw3_text_copy(dd_slice_of(st->block.compare_equality_buf, sizeof st->block.compare_equality_buf),
		                    iw3_cs(eq_text));
	}
	else if (selected > 1 || (one != NULL && one->kind == IW3_ITEM_FOLDER))
	{
		iw3_array chosen;
		iw3_array_init(&chosen, sizeof(iw3_folder_item));
		for (size_t i = 0; i < selected; ++i)
		{
			iw3_folder_item* row = iw3_array_push(&chosen);
			if (row == NULL) break;
			*row = item_to_folder_item(iw3_item_set_at(&s->selected, i));
		}
		iw3_display_panel* panel = (iw3_display_panel*)dd_alloc(iw3_alloc_process(), sizeof(iw3_display_panel));
		if (panel != NULL && chosen.count == selected)
		{
			iw3_display_summary((iw3_folder_item_view){iw3_array_at(&chosen, 0), chosen.count},
			                    (iw3_metadata_ptr_view){0}, selected, panel);
			(void)iw3_text_copy(dd_slice_of(st->block.selection_form_title_buf,
			                                sizeof st->block.selection_form_title_buf),
			                    iw3_text_of(dd_view_of(panel->title, sizeof panel->title)));
			for (size_t i = 0; i < panel->row_count; ++i)
			{
				push_prop_row(st, (dd_string){NULL, 0},
				              iw3_text_of(dd_view_of(panel->rows[i].text, sizeof panel->rows[i].text)),
				              (uint32_t)panel->rows[i].icon);
			}
		}
		else iw3_log(iw3_cs("selection summary"), dd_status_name(DD_NO_MEMORY));
		if (panel != NULL) dd_free(iw3_alloc_process(), panel, sizeof(iw3_display_panel));
		iw3_array_free(&chosen);
	}
	else if (one != NULL)
	{
		iw3_folder_item fi = item_to_folder_item(one);
		if (fi.kind == IW3_ITEM_IMAGE && (fi.width <= 0 || fi.height <= 0) && iw3_text_ieq(fi.path, st->displayed_path))
		{
			fi.width = st->primary_view.source_width;
			fi.height = st->primary_view.source_height;
		}
		const iw3_item_metadata* md = cached_metadata(fi.path);
		iw3_display_panel* panel = (iw3_display_panel*)dd_alloc(iw3_alloc_process(), sizeof(iw3_display_panel));
		if (panel != NULL)
		{
			iw3_display_single(&fi, md, iw3_frame_is_full_screen(), panel);
			(void)iw3_text_copy(dd_slice_of(st->block.selection_form_title_buf,
			                                sizeof st->block.selection_form_title_buf),
			                    iw3_text_of(dd_view_of(panel->title, sizeof panel->title)));
			for (size_t i = 0; i < panel->row_count; ++i)
			{
				push_prop_row(st, (dd_string){NULL, 0},
				              iw3_text_of(dd_view_of(panel->rows[i].text, sizeof panel->rows[i].text)),
				              (uint32_t)panel->rows[i].icon);
			}
			dd_free(iw3_alloc_process(), panel, sizeof(iw3_display_panel));
		}
		if (md != NULL)
		{
			const struct
			{
				const char* label;
				dd_string value;
			} fields[] = {
				{"Description", md->description},
				{"Synopsis", md->synopsis},
				{"Comment", md->comment},
				{"Windows title", dd_string_eq(md->windows_title, md->title) ? iw3_string_empty() : md->windows_title},
				{"Windows subject",
			     dd_string_eq(md->windows_subject, md->description) ? iw3_string_empty() : md->windows_subject},
				{"Windows comment",
			     dd_string_eq(md->windows_comment, md->comment) ? iw3_string_empty() : md->windows_comment},
			};
			txt_str_out text = txt_str_out_make(dd_slice_of(st->block.desc_body_buf, sizeof st->block.desc_body_buf));
			for (size_t i = 0; i < sizeof fields / sizeof fields[0]; ++i)
			{
				if (fields[i].value.len == 0)
				{
					continue;
				}
				if (text.len != 0 || i != 0)
				{
					txt_str_join(&text, iw3_cs(fields[i].label), iw3_cs("\n\n"), false);
					txt_str_join(&text, fields[i].value, iw3_cs(": "), false);
				}
				else
				{
					txt_str_join(&text, fields[i].value, iw3_string_empty(), false);
				}
			}
			const dd_string body = txt_str_out_text(&text);
			const dd_string url = find_first_url(body);
			if (url.len > 0)
			{
				s_media.desc_url = iw3_intern(url);
				(void)iw3_text_copy(dd_slice_of(st->block.desc_urls_buf, sizeof st->block.desc_urls_buf), url);
			}
			show_desc = body.len > 0;
		}
		verbose = cached_verbose(fi.path);
		show_verbose = verbose != NULL && iw3_verbose_info_has_content(verbose);
	}

	if (ui_view_shown(&st->block.view))
	{
		ui_binding b;
		memset(&b, 0, sizeof b);
		b.fields = sel_prop_fields_local;
		b.field_count = (uint32_t)(sizeof sel_prop_fields_local / sizeof sel_prop_fields_local[0]);
		b.records = st->sel_props.p;
		b.count = (uint32_t)st->sel_props.count;
		b.stride = (uint32_t)sizeof(iw3_selection_prop_record);
		b.generation = (uint32_t)(st->metadata_generation + 1u);
		static const ui_field compare_fields[] = {
			{.use = UI_USE_KEY, .type = UI_TYPE_U64, .at = offsetof(iw3_selection_prop_record, key)},
			{.use = UI_USE_TITLE, .type = UI_TYPE_STRING, .at = offsetof(iw3_selection_prop_record, label)},
			{.use = UI_USE_COLUMN,
		     .type = UI_TYPE_STRING,
		     .at = offsetof(iw3_selection_prop_record, value),
		     .text = DD_STR("A"),
		     .width = 112},
			{.use = UI_USE_COLUMN,
		     .type = UI_TYPE_STRING,
		     .at = offsetof(iw3_selection_prop_record, other_value),
		     .text = DD_STR("B"),
		     .width = 112},
		};
		if (show_compare)
		{
			b.fields = compare_fields;
			b.field_count = sizeof compare_fields / sizeof compare_fields[0];
		}
		const dd_status result = ui_bind(&st->block.view, show_compare ? ID_COMPARISON_TABLE : ID_SELECTION_PROPS, b);
		if (result != DD_OK) iw3_log(iw3_cs("selection properties"), dd_status_name(result));
		bool overlay_bound = false;
		if (!show_compare && one != NULL && b.count != 0 &&
		    (one->kind == IW3_ITEM_IMAGE || one->kind == IW3_ITEM_VIDEO || one->kind == IW3_ITEM_AUDIO))
		{
			const dd_status overlay_result = ui_bind(&st->block.view, ID_FULLSCREEN_PROPS, b);
			overlay_bound = overlay_result == DD_OK;
			if (overlay_result != DD_OK)
			{
				iw3_log(iw3_cs("fullscreen selection properties"), dd_status_name(overlay_result));
			}
		}
		iw3_items_fullscreen_properties_changed(overlay_bound);
		const bool hide_details = s->is_full_screen && one != NULL &&
		                          ((one->kind == IW3_ITEM_AUDIO &&
		                            (!st->audio_details || st->fullscreen_audio_key != one->key)) ||
		                           s_media.retro_kind == IW3_PREVIEW_DOCUMENT ||
		                           s_media.retro_kind == IW3_PREVIEW_COMMODORE);
		ui_show(&st->block.view, ID_SELECTION_PROPS, !hide_details && !show_compare && b.count != 0 && result == DD_OK);
		ui_show(&st->block.view, ID_COMPARISON_TABLE, show_compare && result == DD_OK);
		if (one == NULL || one->kind == IW3_ITEM_FOLDER)
		{
			ui_show(&st->block.view, ID_BELOW_SECTION, false);
		}

		sync_verbose_rows(st, one != NULL ? one->path : iw3_string_empty(), show_verbose ? verbose : NULL);
		if (!st->verbose_metadata) release_verbose_pictures(&st->verbose_rows);
		const bool photo = one != NULL && one->kind == IW3_ITEM_IMAGE;
		const bool media = photo || (one != NULL && iw3_media_is_media(one->kind));
		const bool pictures = photo || (show_compare && first->kind == IW3_ITEM_IMAGE);
		const bool windowed = selected != 0 && !s->is_full_screen;
		const bool file = windowed && one != NULL && !media && one->kind != IW3_ITEM_FOLDER;
		const bool expanded_reader = one != NULL && s->is_full_screen &&
		                             (one->kind == IW3_ITEM_DOCUMENT || one->kind == IW3_ITEM_OTHER) &&
		                             !iw3_items_retro_in_place(st);
		ui_show(&st->block.view, ID_SELECTION_PANEL, selected != 0 && !expanded_reader);
		ui_show(&st->block.view, ID_FILE_HEADING, file);
		ui_update(&st->block.view, ID_FILE_TITLE);
		ui_show(&st->block.view, ID_SELECTION_FORM_TITLE,
		        !file && !hide_details && st->block.selection_form_title_buf[0] != '\0');
		ui_show(&st->block.view, ID_SELECTION_VIEWING, windowed && (media || pictures || iw3_items_collage_active(s)));
		ui_show(&st->block.view, ID_SELECTION_ZOOM, pictures);
		ui_show(&st->block.view, ID_SELECTION_SLIDESHOW, media);
		ui_show(&st->block.view, ID_SELECTION_PIN, media);
		ui_show(&st->block.view, ID_SELECTION_ACTIONS, windowed && !show_compare);
		ui_show(&st->block.view, ID_SELECTION_RULE, windowed && !show_compare && b.count != 0 && result == DD_OK);
		ui_show(&st->block.view, ID_SELECTION_EDIT, media);
		ui_show(&st->block.view, ID_SELECTION_ROTATE_LEFT, photo);
		ui_show(&st->block.view, ID_SELECTION_ROTATE_RIGHT, photo);
		ui_show(&st->block.view, ID_COMPARE_ACTIONS, show_compare);
		ui_show(&st->block.view, ID_COMPARE_SPLIT, show_compare && pictures);
		ui_show(&st->block.view, ID_DESC_SECTION, !expanded_reader && !hide_details && show_desc);
		ui_show(&st->block.view, ID_VERBOSE_SECTION,
		        !expanded_reader && !hide_details && show_verbose && st->verbose_rows.count != 0);
		ui_show(&st->block.view, ID_VERBOSE_PANEL, show_verbose && st->verbose_metadata && st->verbose_rows.count != 0);
		iw3_text_copy(dd_slice_of(st->block.verbose_toggle_buf, sizeof st->block.verbose_toggle_buf),
		              iw3_cs(st->verbose_metadata ? "Hide detailed metadata" : "Show detailed metadata"));
		ui_update(&st->block.view, ID_VERBOSE_TOGGLE);
		ui_update(&st->block.view, ID_SELECTION_FORM_TITLE);
		ui_update(&st->block.view, ID_COMPARE_EQUALITY);
		ui_update(&st->block.view, ID_DESC_BODY);
		ui_update(&st->block.view, ID_DESC_URLS);
	}
}

void iw3_items_rebuild_properties(iw3_view_state* s)
{
	iw3_view_items_state* st = iw3_items_state();
	if (iw3_items_comparison_active(s))
	{
		queue_compare_equality(s);
	}
	else
	{
		++s_media.compare_equality_gen;
		st->compare_equality = IW3_COMPARE_EQUALITY_UNKNOWN;
	}
	iw3_items_rebuild_selection_stack(s);

	iw3_array wanted;
	iw3_array_init(&wanted, sizeof(dd_string));

	if (s != NULL && s->selected.items.count > 0)
	{
		const size_t n = iw3_min_size(s->selected.items.count, IW3_COMPARE_METADATA_LIMIT);
		for (size_t i = 0; i < n; ++i)
		{
			const iw3_item* it = iw3_item_set_at(&s->selected, i);
			if (it != NULL && it->kind != IW3_ITEM_FOLDER && cached_metadata(it->path) == NULL)
			{
				dd_string* slot = (dd_string*)iw3_array_push(&wanted);
				if (slot != NULL)
				{
					*slot = it->path;
				}
			}
		}
		if (s->selected.items.count == 1)
		{
			const iw3_item* one = iw3_item_set_at(&s->selected, 0);
			if (one != NULL && one->kind != IW3_ITEM_FOLDER)
			{
				queue_verbose_metadata(s, one->path);
			}
		}
	}
	else if (st->displayed_path.len > 0)
	{
		if (cached_metadata(st->displayed_path) == NULL)
		{
			dd_string* slot = (dd_string*)iw3_array_push(&wanted);
			if (slot != NULL)
			{
				*slot = st->displayed_path;
			}
		}
		queue_verbose_metadata(s, st->displayed_path);
	}

	const size_t sel_count = s != NULL ? s->selected.items.count : 0;
	queue_metadata(s, wanted, sel_count > 2, sel_count);
}

/* ---- Text selection API -------------------------------------------------------------------------------------- */

bool iw3_view_items_text_has_keyboard(void)
{
	const iw3_view_items_state* st = iw3_items_state();
	return s_media.text_focused && !iw3_items_immersive_zoom(st) && st->block.desc_body_buf[0] != '\0';
}

bool iw3_view_items_text_selected(void)
{
	const iw3_view_items_state* st = iw3_items_state();
	return iw3_view_items_text_has_keyboard() && st->block.desc_body.anchor != st->block.desc_body.caret;
}

bool iw3_view_items_copy_text_selection(void)
{
	if (!iw3_view_items_text_selected())
	{
		return false;
	}
	const iw3_view_items_state* st = iw3_items_state();
	const uint32_t a = st->block.desc_body.anchor;
	const uint32_t c = st->block.desc_body.caret;
	const uint32_t lo = a < c ? a : c;
	const uint32_t hi = a < c ? c : a;
	const size_t len = strlen(st->block.desc_body_buf);
	if (hi > len || lo >= hi)
	{
		return false;
	}
	const dd_string sel = {(const uint8_t*)(st->block.desc_body_buf + lo), (size_t)(hi - lo)};
	return pf_clipboard_set(&(pf_clip_data){.text = sel}) == DD_OK;
}

bool iw3_view_items_select_all_text(void)
{
	if (!iw3_view_items_text_has_keyboard())
	{
		return false;
	}
	iw3_view_items_state* st = iw3_items_state();
	st->block.desc_body.anchor = 0;
	st->block.desc_body.caret = (uint32_t)strlen(st->block.desc_body_buf);
	ui_update(&st->block.view, ID_DESC_BODY);
	return true;
}

bool iw3_view_items_clear_text_selection(void)
{
	if (!iw3_view_items_text_selected())
	{
		return false;
	}
	iw3_view_items_state* st = iw3_items_state();
	st->block.desc_body.anchor = 0;
	st->block.desc_body.caret = 0;
	s_media.text_focused = false;
	ui_update(&st->block.view, ID_DESC_BODY);
	return true;
}

bool iw3_items_clear_text_selection(void)
{
	return iw3_view_items_clear_text_selection();
}

/* ---- Input handling: pointer, keyboard, wheel, gestures, drop, context menu (ImageCanvasInput.cpp) ----------- */

static void pan_active_view(iw3_view_state* s, int32_t dx, int32_t dy)
{
	iw3_view_items_state* st = iw3_items_state();
	iw3_canvas_image_view* v = iw3_items_active_view(st);
	const ld_rectf vp = {(float)v->bounds.left, (float)v->bounds.top, (float)(v->bounds.right - v->bounds.left),
	                     (float)(v->bounds.bottom - v->bounds.top)};
	iw3_zoom_view_state_pan_pixels(&v->zoom, vp, dx, dy);
	iw3_items_update_shown(s);
	iw3_items_rebuild_layout(s);
}

uint32_t iw3_items_handle_canvas_pointer(iw3_view_state* s, uint32_t id, const ui_input* in)
{
	if (in == NULL)
	{
		return UI_DEFAULT;
	}
	iw3_view_items_state* st = iw3_items_state();

	if (id == ID_MEDIA_MONITOR)
	{
		ensure_monitors_init();
		if (monitor_needs_space())
		{
			const ld_rectf bounds = st->block.media_monitor.control.bounds;
			st->block.media_monitor.cursor = UI_CURSOR_LINK;
			if (in->kind == UI_IN_POINTER_UP && in->button == UI_POINTER_LEFT && s_media.expand_pressed &&
			    in->at.x >= 0 && in->at.y >= 0 && in->at.x < bounds.width && in->at.y < bounds.height)
			{
				s_media.expand_pressed = false;
				iw3_frame_invoke(IW3_CMD_FULLSCREEN);
				return UI_DONE;
			}
			if (in->kind != UI_IN_POINTER_MOVE)
			{
				s_media.expand_pressed = in->kind == UI_IN_POINTER_DOWN && in->button == UI_POINTER_LEFT;
			}
			return UI_DONE;
		}
		if (s_media.retro_kind == IW3_PREVIEW_SID)
		{
			const uint32_t res = iw3_sid_monitor_pointer(&s_media.sid_monitor, &st->block.view, in);
			st->block.media_monitor.cursor = s_media.sid_monitor.canvas.cursor;
			if (res == UI_DONE) ui_update(&st->block.view, ID_MEDIA_MONITOR);
			return res;
		}
		if (s_media.retro_kind == IW3_PREVIEW_TRACKER)
		{
			const uint32_t res = iw3_tracker_monitor_pointer(&s_media.tracker_monitor, &st->block.view, in);
			st->block.media_monitor.cursor = s_media.tracker_monitor.canvas.cursor;
			if (res == UI_DONE) ui_update(&st->block.view, ID_MEDIA_MONITOR);
			return res;
		}
		if (s_media.retro_kind == IW3_PREVIEW_COMMODORE)
		{
			iw3_display_state* const disp = current_display(s);
			uint32_t res = UI_DEFAULT;
			if (disp != NULL && disp->c64 != NULL)
			{
				const float scale = st->block.view.scale > 0.0f ? st->block.view.scale : 1.0f;
				ui_input adj = *in;
				adj.at.y -= (float)(s_media.c64_screen.controls_bounds.top - s_media.c64_monitor_bounds.top) / scale;
				res = iw3_c64_screen_pointer(&s_media.c64_screen, &st->block.view, &adj);
				st->block.media_monitor.cursor = s_media.c64_screen.controls.cursor;
			}
			else if (s_media.c64_is_cart)
			{
				res = iw3_c64_cartridge_pointer(&s_media.c64_cart, &st->block.view, in);
				st->block.media_monitor.cursor = s_media.c64_cart.canvas.cursor;
			}
			else if (s_media.c64_disk_init)
			{
				res = iw3_c64_disk_pointer(&s_media.c64_disk, &st->block.view, in);
				st->block.media_monitor.cursor = s_media.c64_disk.canvas.cursor;
			}
			if (res == UI_DONE) ui_update(&st->block.view, ID_MEDIA_MONITOR);
			return res;
		}
		if (iw3_items_media_preview(st) && st->displayed_kind == IW3_ITEM_AUDIO)
		{
			return iw3_music_visualizer_pointer(in);
		}
		if (iw3_items_media_preview(st) && in->kind == UI_IN_POINTER_DOWN && in->button == UI_POINTER_LEFT)
		{
			iw3_view_items_play_pause(s);
			return UI_DONE;
		}
		return UI_DEFAULT;
	}

	if (id == ID_MEDIA_COLLAGE && in->kind == UI_IN_POINTER_DOWN && in->button == UI_POINTER_LEFT)
	{
		for (size_t i = 0; i < st->collage_count; ++i)
		{
			const ld_rectf r = st->collage[i].bounds;
			if (in->at.x >= r.x && in->at.x < r.x + r.width && in->at.y >= r.y && in->at.y < r.y + r.height)
			{
				iw3_frame_make_visible(st->collage[i].item_key);
				return UI_DONE;
			}
		}
		return UI_DEFAULT;
	}

	if (id != ID_MEDIA_VIEWER && id != ID_ZOOM_VIEWER)
	{
		return UI_DEFAULT;
	}

	switch (in->kind)
	{
	case UI_IN_POINTER_DOWN:
		s_media.text_focused = false;
		if (in->button == UI_POINTER_LEFT)
		{
			if (iw3_items_media_preview(st))
			{
				iw3_view_items_play_pause(s);
				return UI_DONE;
			}
			if (iw3_items_comparison_active(s) && st->split_compare && !iw3_items_immersive_zoom(st))
			{
				const ld_rect b = st->primary_view.bounds;
				const int32_t w = iw3_max_i32(1, b.right - b.left);
				st->dragging_split_compare = true;
				st->split_compare_pos = iw3_clamp_f64(((double)in->at.x - (double)b.left) / (double)w, 0.0, 1.0);
				set_window_cursor(PF_CURSOR_SIZE_WE);
				iw3_items_rebuild_layout(s);
				return UI_DONE;
			}
			if ((in->mods & UI_MOD_CTRL) != 0)
			{
				s_media.selecting_zoom = true;
				s_media.zoom_sel_start = in->at;
				s_media.zoom_sel_cur = in->at;
				return UI_DONE;
			}
			if ((in->mods & UI_MOD_SHIFT) != 0)
			{
				iw3_items_step_zoom(s, 1, in->at);
				return UI_DONE;
			}
			if (in->clicks == 2)
			{
				iw3_view_items_set_fit(s, !iw3_view_items_fit());
				return UI_DONE;
			}
			if (!iw3_zoom_view_state_is_fit(&iw3_items_active_view(st)->zoom))
			{
				s_media.panning_image = true;
				s_media.image_drag_origin = in->at;
				s_media.image_drag_point = (ld_pointf){0.0f, 0.0f};
				set_window_cursor(PF_CURSOR_SIZE_ALL);
				return UI_DONE;
			}
			return UI_DEFAULT;
		}
		if (in->button == UI_POINTER_RIGHT && (in->mods & UI_MOD_SHIFT) != 0)
		{
			s_media.suppress_context_menu = true;
			iw3_items_step_zoom(s, -1, in->at);
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_IN_POINTER_MOVE:
		if (st->dragging_split_compare)
		{
			const ld_rect b = st->primary_view.bounds;
			const int32_t w = iw3_max_i32(1, b.right - b.left);
			st->split_compare_pos = iw3_clamp_f64(((double)in->at.x - (double)b.left) / (double)w, 0.0, 1.0);
			set_window_cursor(PF_CURSOR_SIZE_WE);
			iw3_items_rebuild_layout(s);
			return UI_DONE;
		}
		if (s_media.panning_image)
		{
			const int32_t dx = (int32_t)llround((double)(in->at.x - s_media.image_drag_origin.x));
			const int32_t dy = (int32_t)llround((double)(in->at.y - s_media.image_drag_origin.y));
			const int32_t prev_x = (int32_t)llround((double)s_media.image_drag_point.x);
			const int32_t prev_y = (int32_t)llround((double)s_media.image_drag_point.y);
			pan_active_view(s, dx - prev_x, dy - prev_y);
			s_media.image_drag_point = (ld_pointf){(float)dx, (float)dy};
			return UI_DONE;
		}
		if (s_media.selecting_zoom)
		{
			s_media.zoom_sel_cur = in->at;
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_IN_POINTER_UP:
		if (st->dragging_split_compare)
		{
			st->dragging_split_compare = false;
			set_window_cursor(PF_CURSOR_NORMAL);
			return UI_DONE;
		}
		if (s_media.panning_image)
		{
			s_media.panning_image = false;
			set_window_cursor(PF_CURSOR_NORMAL);
			return UI_DONE;
		}
		if (s_media.selecting_zoom)
		{
			s_media.selecting_zoom = false;
			const float w = fabsf(s_media.zoom_sel_cur.x - s_media.zoom_sel_start.x);
			const float h = fabsf(s_media.zoom_sel_cur.y - s_media.zoom_sel_start.y);
			if (w >= 8.0f && h >= 8.0f)
			{
				const ld_pointf centre = {
					(s_media.zoom_sel_start.x + s_media.zoom_sel_cur.x) * 0.5f,
					(s_media.zoom_sel_start.y + s_media.zoom_sel_cur.y) * 0.5f,
				};
				iw3_items_step_zoom(s, 1, centre);
			}
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_IN_CAPTURE_LOST:
		st->dragging_split_compare = false;
		s_media.panning_image = false;
		s_media.selecting_zoom = false;
		s_media.dragging_other_shown = false;
		s_media.dragging_compare_scrubber = false;
		set_window_cursor(PF_CURSOR_NORMAL);
		return UI_DONE;

	case UI_IN_WHEEL:
		if (s_media.retro_kind == IW3_PREVIEW_DOCUMENT || s_media.retro_kind == IW3_PREVIEW_COMMODORE)
			return UI_DEFAULT;
		if ((in->mods & UI_MOD_CTRL) != 0)
		{
			iw3_items_step_zoom(s, in->delta.y < 0.0f ? 1 : -1, in->at);
			return UI_DONE;
		}
		iw3_view_items_navigate_selection(s, in->delta.y < 0.0f, false, false, (in->mods & UI_MOD_SHIFT) != 0);
		return UI_DONE;

	case UI_IN_ZOOM:
		if (!iw3_items_media_preview(st) && in->delta.x > 0.0f)
		{
			iw3_items_step_zoom(s, in->delta.x >= 1.0f ? 1 : -1, in->at);
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_IN_POINTER_LEAVE:
	case UI_IN_KEY_DOWN:
	case UI_IN_KEY_UP:
	case UI_IN_TEXT:
	case UI_IN_COMPOSE:
	case UI_IN_FOCUS:
	case UI_IN_DRAG_ENTER:
	case UI_IN_DRAG_OVER:
	case UI_IN_DRAG_LEAVE:
	case UI_IN_DROP:
	case UI_IN_DRAG_DONE:
	case UI_IN_CLOSED:
	case UI_IN_MOVED: return UI_DEFAULT;
	}
	return UI_DEFAULT;
}

uint32_t iw3_items_handle_canvas_key(iw3_view_state* s, uint32_t id, const ui_input* in)
{
	if (in == NULL || in->kind != UI_IN_KEY_DOWN)
	{
		return UI_DEFAULT;
	}
	iw3_view_items_state* st = iw3_items_state();
	if (iw3_view_items_machine_running())
	{
		if (iw3_view_items_machine_key(in->key, in->mods))
		{
			return UI_DONE;
		}
		if (in->key == UI_KEY_ESCAPE && (in->mods & (UI_MOD_CTRL | UI_MOD_SHIFT | UI_MOD_ALT)) == 0)
		{
			iw3_view_items_stop_c64();
			return UI_DONE;
		}
	}
	if (id == ID_MEDIA_MONITOR)
	{
		ensure_monitors_init();
		if (s_media.retro_kind == IW3_PREVIEW_SID)
		{
			const uint32_t r = iw3_sid_monitor_key(&s_media.sid_monitor, &st->block.view, in);
			if (r != UI_DEFAULT)
			{
				return r;
			}
		}
		else if (s_media.retro_kind == IW3_PREVIEW_TRACKER)
		{
			const uint32_t r = iw3_tracker_monitor_key(&s_media.tracker_monitor, &st->block.view, in);
			if (r != UI_DEFAULT)
			{
				ui_update(&st->block.view, ID_MEDIA_MONITOR);
				return r;
			}
		}
	}

	const bool ctrl = (in->mods & UI_MOD_CTRL) != 0;
	const bool shift = (in->mods & UI_MOD_SHIFT) != 0;
	const bool alt = (in->mods & UI_MOD_ALT) != 0;
	const bool plain = !ctrl && !shift && !alt;

	if (ctrl && in->key == '1' && iw3_view_items_can_zoom())
	{
		iw3_view_items_zoom_to_actual_size(s);
		return UI_DONE;
	}
	if (((ctrl && in->key == '0') || (plain && in->key == 'Z')) && iw3_view_items_can_zoom())
	{
		iw3_view_items_set_fit(s, !iw3_view_items_fit());
		return UI_DONE;
	}
	if (plain && in->key == UI_KEY_ESCAPE && iw3_view_items_ops.escape != NULL)
	{
		return iw3_view_items_ops.escape(s) ? UI_DONE : UI_DEFAULT;
	}

	iw3_canvas_image_view* v = iw3_items_active_view(st);
	if (plain && !iw3_zoom_view_state_is_fit(&v->zoom))
	{
		if (in->key == UI_KEY_LEFT || in->key == UI_KEY_RIGHT || in->key == UI_KEY_UP || in->key == UI_KEY_DOWN)
		{
			const int32_t dx = in->key == UI_KEY_LEFT ? 48 : (in->key == UI_KEY_RIGHT ? -48 : 0);
			const int32_t dy = in->key == UI_KEY_UP ? 48 : (in->key == UI_KEY_DOWN ? -48 : 0);
			pan_active_view(s, dx, dy);
			return UI_DONE;
		}
		if (in->key == UI_KEY_HOME || in->key == UI_KEY_END)
		{
			ld_pointf center = iw3_zoom_view_state_center(&v->zoom);
			center.x = in->key == UI_KEY_HOME ? 0.0f : 1.0f;
			iw3_zoom_view_state_set_center(&v->zoom, center);
			iw3_items_update_shown(s);
			iw3_items_rebuild_layout(s);
			return UI_DONE;
		}
		if (in->key == UI_KEY_PAGE_UP || in->key == UI_KEY_PAGE_DOWN)
		{
			const int32_t direction = in->key == UI_KEY_PAGE_DOWN ? 1 : -1;
			int32_t current = current_focus_order_index(s);
			if (s != NULL && current < 0 && direction < 0)
			{
				current = (int32_t)s->listing.order.count;
			}
			const int32_t next = next_viewable_index(s, current, direction);
			if (next >= 0)
			{
				iw3_view_items_select_index(next, false, false);
			}
			return UI_DONE;
		}
	}

	return UI_DEFAULT;
}

uint32_t iw3_items_handle_view_event(iw3_view_state* s, const ui_event* e, ui_reply* reply)
{
	if (e == NULL)
	{
		return UI_DEFAULT;
	}
	iw3_view_items_state* st = iw3_items_state();

	switch (e->type)
	{
	case UI_EV_OPENED:
		ensure_monitors_init();
		(void)ui_view_timer(&st->block.view, IW3_TIMER_PLAYBACK_TICK, 50u);
		return UI_DONE;

	case UI_EV_CLOSED:
		(void)ui_view_timer(&st->block.view, IW3_TIMER_PLAYBACK_TICK, 0u);
		(void)iw3_view_items_stop_media(s);
		return UI_DONE;

	case UI_EV_TIMER:
		if (e->id == IW3_TIMER_PLAYBACK_TICK)
		{
			iw3_items_tick_retro(s);
			iw3_items_tick_zoom_nav();
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_OPEN:
		if (e->id == ID_BELOW_LIST && !s_media.inside_zip && e->item > 0 && e->item <= s_media.entries.count)
		{
			if (iw3_archive_enter(&s_media.browser, e->item))
			{
				const dd_status status = preview_mode(&st->block, 3);
				st->block.below_list.items.scroll.offset = (ui_scroll_point){0};
				const dd_string folder = s_media.browser.folder;
				snprintf(st->block.doc_caption, sizeof st->block.doc_caption, "%.*s%s", (int)folder.len, folder.p,
				         status != DD_OK                ? " - Cannot read directory"
				         : !s_media.browser.order.count ? " - Empty folder"
				                                        : "");
				ui_update(&st->block.view, ID_DOC_TITLE);
				return UI_DONE;
			}
			const iw3_directory_entry* member = iw3_array_at(&s_media.entries, (size_t)e->item - 1);
			s_media.directory_offset = st->block.below_list.items.scroll.offset;
			clear_reader(st);
			s_media.inside_zip = true;
			request_preview(st, false, member);
			return UI_DONE;
		}
		if (e->id == ID_ITEMS_TILES && s != NULL)
		{
			const iw3_item* it = iw3_listing_find(&s->listing, e->item);
			if (it != NULL)
			{
				iw3_frame_activate_item(it->path);
				return UI_DONE;
			}
		}
		return UI_DEFAULT;

	case UI_EV_PRESS:
		if (e->id == ID_DOC_BACK && (s_media.inside_zip || s_media.browser.folder.len))
		{
			const bool from_member = s_media.inside_zip;
			if (from_member) clear_reader(st);
			else iw3_archive_up(&s_media.browser);
			s_media.inside_zip = false;
			const dd_status status = preview_mode(&st->block, 3);
			st->block.below_list.items.scroll.offset = from_member ? s_media.directory_offset : (ui_scroll_point){0};
			if (status == DD_OK && s_media.browser.folder.len)
			{
				iw3_text_copy(dd_slice_of(st->block.doc_caption, sizeof st->block.doc_caption), s_media.browser.folder);
				ui_update(&st->block.view, ID_DOC_TITLE);
			}
			else preview_caption(&st->block, st->displayed_path, status == DD_OK ? "" : "Cannot display directory");
			return UI_DONE;
		}
		if (e->id == ID_DOC_TEXT || e->id == ID_DOC_WRAP || e->id == ID_DOC_HEX || e->id == ID_DOC_RENDER)
		{
			if (e->id == ID_DOC_WRAP) s_media.wrap = !s_media.wrap;
			const uint32_t mode = e->id == ID_DOC_HEX      ? 2u
			                      : e->id == ID_DOC_RENDER ? (s_media.csv.columns ? 3u : 4u)
			                                               : 1u;
			const dd_status status = preview_mode(&st->block, mode);
			if (status != DD_OK) preview_caption(&st->block, st->displayed_path, "Cannot display preview");
			return UI_DONE;
		}
		if (e->id == ID_COMPARE_DELETE_A || e->id == ID_COMPARE_DELETE_B)
		{
			const iw3_item* a;
			const iw3_item* b;
			if (comparison_columns(s, &a, &b))
			{
				iw3_frame_delete_path((e->id == ID_COMPARE_DELETE_A ? a : b)->path);
			}
			return UI_DONE;
		}
		if (e->id == ID_COMPARE_UNSELECT_A || e->id == ID_COMPARE_UNSELECT_B)
		{
			const iw3_item* a;
			const iw3_item* b;
			if (comparison_columns(s, &a, &b))
			{
				const uint64_t remove = e->id == ID_COMPARE_UNSELECT_A ? a->key : b->key;
				const uint64_t keep = e->id == ID_COMPARE_UNSELECT_A ? b->key : a->key;
				if (s->pin_item_key == remove)
				{
					iw3_view_items_clear_pin(s);
				}
				const uint64_t previous = s->focus_key;
				iw3_view_state_select_item(s, keep, false, false, false);
				iw3_items_notify_selection(s);
				ui_changed(&st->block.view, ID_ITEMS_TILES, 0);
				iw3_frame_item_focus_changed(s->focus_key, previous);
				iw3_frame_update_selection_status();
			}
			return UI_DONE;
		}
		if (e->id == ID_VIDEO_PLAY_PAUSE)
		{
			iw3_view_items_play_pause(s);
			return UI_DONE;
		}
		if (e->id == ID_FULLSCREEN_PLAY || e->id == ID_FULLSCREEN_VIDEO)
		{
			if (st->fullscreen_overlay && (e->id == ID_FULLSCREEN_VIDEO || st->fullscreen_overlay_visible) &&
			    st->fullscreen_key != 0 && st->fullscreen_image_generation == st->image_generation &&
			    (e->id == ID_FULLSCREEN_PLAY ? st->fullscreen_transport : st->block.fullscreen_media.shown == 1))
			{
				iw3_view_items_play_pause(s);
			}
			return UI_DONE;
		}
		if (e->id == ID_COMPARE_FLIP)
		{
			const iw3_item* a;
			const iw3_item* b;
			if (comparison_columns(s, &a, &b))
			{
				const dd_string next_first = b->path;
				(void)iw3_items_load(s, next_first);
				iw3_items_request_comparison_image(s, a->key);
				iw3_items_rebuild_selection_stack(s);
			}
			return UI_DONE;
		}
		if (e->id == ID_VERBOSE_COPY)
		{
			copy_verbose_metadata(st);
			return UI_DONE;
		}
		if (e->id == ID_DESC_COPY)
		{
			const dd_string body = iw3_text_of(dd_view_of(st->block.desc_body_buf, sizeof st->block.desc_body_buf));
			if (body.len > 0)
			{
				(void)pf_clipboard_set(&(pf_clip_data){.text = body});
			}
			return UI_DONE;
		}
		if (e->id == ID_DESC_EDIT)
		{
			iw3_frame_invoke(IW3_CMD_EDIT);
			return UI_DONE;
		}
		if (e->id == ID_DESC_URLS && s_media.desc_url.len > 0)
		{
			(void)sys_open_url(s_media.desc_url, NULL);
			return UI_DONE;
		}
		if (e->id == ID_FOOTER_ACTION_BTN && e->item < IW3_MAX_FOOTER_ACTIONS)
		{
			const uint32_t cmd = st->block.footer_action_items[e->item].command;
			if (cmd != 0)
			{
				iw3_frame_invoke((iw3_command)cmd);
				return UI_DONE;
			}
		}
		return UI_DEFAULT;

	case UI_EV_CHANGE:
	case UI_EV_COMMIT:
		if (e->id == ID_FULLSCREEN_SCRUBBER)
		{
			const iw3_playback_status* ps = s_media.player != NULL ? iw3_av_player_status(s_media.player) : NULL;
			if (st->fullscreen_transport && st->fullscreen_overlay_visible && st->fullscreen_key != 0 &&
			    st->fullscreen_image_generation == st->image_generation && ps != NULL && ps->can_seek &&
			    ps->duration > 0 && iw3_text_ieq(iw3_av_player_path(s_media.player), st->displayed_path))
			{
				const int64_t ticks = iw3_av_seek_position((int32_t)llround(e->in.number), ps->duration);
				iw3_av_player_seek(s_media.player, ticks, e->type == UI_EV_CHANGE);
			}
			return UI_DONE;
		}
		if (e->id == ID_VIDEO_SCRUBBER)
		{
			const bool scrubbing = e->type == UI_EV_CHANGE;
			if (iw3_items_comparing_videos(s))
			{
				iw3_items_request_compare_video_frames(s, e->in.number / 1000.0);
				return UI_DONE;
			}
			if (s_media.player != NULL)
			{
				const iw3_playback_status* ps = iw3_av_player_status(s_media.player);
				if (ps != NULL && ps->duration > 0)
				{
					const int64_t ticks = iw3_av_seek_position((int32_t)llround(e->in.number), ps->duration);
					iw3_av_player_seek(s_media.player, ticks, scrubbing);
				}
			}
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_LINK:
		if (e->in.text.len > 0)
		{
			(void)sys_open_url(e->in.text, NULL);
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_CONTEXT:
		if (s_media.suppress_context_menu)
		{
			s_media.suppress_context_menu = false;
			return UI_DONE;
		}
		if (e->id == ID_ITEMS_TILES || e->id == ID_MEDIA_VIEWER || e->id == ID_ZOOM_VIEWER ||
		    e->id == ID_FULLSCREEN_VIDEO || e->id == ID_MEDIA_MONITOR || e->id == ID_MEDIA_COLLAGE)
		{
			(void)ui_menu_show(&st->block.view, IW3_MENU_ITEMS, e->id, e->item, e->in.point);
			return UI_DONE;
		}
		if (e->id == ID_SELECTION_PROPS || e->id == ID_DESC_BODY)
		{
			(void)ui_menu_show(&st->block.view, IW3_MENU_ITEMS, e->id, e->item, e->in.point);
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_FOCUS: s_media.text_focused = (e->in.value != 0 && e->id == ID_DESC_BODY); return UI_DEFAULT;

	case UI_Q_LINE:
	case UI_Q_PICTURE:
		if (e->id == ID_VERBOSE_TREE) return verbose_detail(&st->verbose_rows, e, reply);
		return iw3_frame_common_event(&st->block.view, e, reply);

	case UI_EV_SELECT: return iw3_frame_common_event(&st->block.view, e, reply);

	case UI_Q_TOOLTIP:
		if (e->id == ID_MEDIA_MONITOR)
		{
			if (s_media.retro_kind == IW3_PREVIEW_TRACKER)
			{
				return iw3_tracker_monitor_tooltip(&s_media.tracker_monitor, st->block.view.scale, e->in.point, reply);
			}
			if (s_media.retro_kind == IW3_PREVIEW_COMMODORE)
			{
				iw3_display_state* const disp = current_display(s);
				if (disp == NULL || disp->c64 == NULL)
				{
					if (s_media.c64_is_cart)
					{
						return iw3_c64_cartridge_tooltip(&s_media.c64_cart, st->block.view.scale, e->in.point, reply);
					}
					if (s_media.c64_disk_init)
					{
						return iw3_c64_disk_tooltip(&s_media.c64_disk, st->block.view.scale, e->in.point, reply);
					}
				}
			}
		}
		return UI_DEFAULT;

	case UI_Q_SNAPSHOT:
		if (e->id == ID_MEDIA_MONITOR)
		{
			ensure_monitors_init();
			if (s_media.retro_kind == IW3_PREVIEW_SID)
			{
				return iw3_sid_monitor_snapshot(&s_media.sid_monitor, reply);
			}
			if (s_media.retro_kind == IW3_PREVIEW_TRACKER)
			{
				return iw3_tracker_monitor_snapshot(&s_media.tracker_monitor, reply);
			}
			if (s_media.retro_kind == IW3_PREVIEW_COMMODORE)
			{
				iw3_display_state* const disp = current_display(s);
				if (disp != NULL && disp->c64 != NULL)
				{
					return iw3_c64_screen_snapshot(&s_media.c64_screen, reply);
				}
				if (s_media.c64_is_cart)
				{
					return iw3_c64_cartridge_snapshot(&s_media.c64_cart, reply);
				}
				if (s_media.c64_disk_init)
				{
					return iw3_c64_disk_snapshot(&s_media.c64_disk, reply);
				}
			}
			if (iw3_items_media_preview(st) && st->displayed_kind == IW3_ITEM_AUDIO)
			{
				return iw3_music_visualizer_snapshot(&s_media.spectrum, st->block.media_monitor.control.bounds, reply);
			}
		}
		return UI_DEFAULT;

	case UI_EV_TOGGLE:
		if (e->id == ID_COMPARE_PIN_A || e->id == ID_COMPARE_PIN_B)
		{
			const iw3_item* a;
			const iw3_item* b;
			if (comparison_columns(s, &a, &b))
			{
				iw3_view_items_toggle_pin(s, (e->id == ID_COMPARE_PIN_A ? a : b)->path);
			}
			return UI_DONE;
		}
		return iw3_frame_common_event(&st->block.view, e, reply);

	/* A command's id is a command's, never a control's: Folder tree and Forward share Pin A and Pin B's numbers. */
	case UI_EV_COMMAND: return iw3_frame_common_event(&st->block.view, e, reply);

	case UI_EV_CANCEL:
	case UI_EV_EXPAND:
	case UI_EV_COLLAPSE:
	case UI_EV_RENAME:
	case UI_EV_DROP:
	case UI_EV_RANGE:
	case UI_EV_CLOSE:
	case UI_EV_MOVE:
	case UI_EV_VIEW:
	case UI_Q_MENU:
	case UI_Q_COMPLETIONS:
	case UI_Q_WHY:
	case UI_Q_DRAG:
	case UI_Q_DROP:
	case UI_Q_CLOSE:
	case UI_Q_VALIDATE:
	case UI_Q_CELL:
	case UI_EV_PAINT:
	case UI_EV_POINTER:
	case UI_EV_KEY:
	case UI_EV_TEXT:
	case UI_EV_RESIZED:
	case UI_EV_THEME:
	case UI_EV_SCALE:
	case UI_EV_POSTED: return iw3_frame_common_event(&st->block.view, e, reply);
	}
	return UI_DEFAULT;
}

void iw3_items_media_reset(void)
{
	iw3_view_items_state* st = iw3_items_state();
	if (ui_view_shown(&st->block.view)) sync_verbose_rows(st, iw3_string_empty(), NULL);
	else release_verbose_pictures(&st->verbose_rows);
	iw3_array_free(&st->verbose_rows);
	dd_arena_free(&s_media.verbose_titles);
	iw3_view_state_stop_c64(st->view_state != NULL ? st->view_state : iw3_view_state_instance());
	clear_c64_ui();
	retro_clear_below(st);
	iw3_array_free(&s_media.doc_bytes);
	if (s_media.player != NULL)
	{
		iw3_av_player_destroy(s_media.player);
		s_media.player = NULL;
	}
	if (s_media.monitors_init)
	{
		iw3_tracker_monitor_destroy(&s_media.tracker_monitor);
	}
	iw3_array_free(&s_media.metadata_cache);
	for (size_t i = 0; i < s_media.verbose_cache.count; ++i)
	{
		iw3_cached_verbose* v = (iw3_cached_verbose*)iw3_array_at(&s_media.verbose_cache, i);
		iw3_verbose_info_free(&v->info);
	}
	iw3_array_free(&s_media.verbose_cache);
	st->shown_subtitle[0] = '\0';
	clear_bitmap_captions();
	clear_video_frame(st);
	memset(&s_media, 0, sizeof s_media);
}

void iw3_view_items_scrub_for_tests(iw3_view_state* s, double fraction, bool scrubbing)
{
	(void)s;
	if (s_media.player == NULL)
	{
		return;
	}
	const iw3_playback_status* ps = iw3_av_player_status(s_media.player);
	if (ps != NULL && ps->duration > 0)
	{
		const int32_t slider_val = (int32_t)llround(iw3_clamp_f64(fraction, 0.0, 1.0) * 1000.0);
		const int64_t ticks = iw3_av_seek_position(slider_val, ps->duration);
		iw3_av_player_seek(s_media.player, ticks, scrubbing);
	}
}
