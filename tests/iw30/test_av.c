// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: MediaTests.h and RetroTests.h ported to C17: media metadata, posters, duration sorting, decoding,
// packet-copy media edits, subtitles, audio visualizer, headless playback, and C64/SID/tracker/document previews.

#include "test.h"

#include "app.h"
#include "app_undo.h"
#include "av_format.h"
#include "av_host.h"
#include "av_player.h"
#include "av_sid.h"
#include "av_sound.h"
#include "av_subtitle.h"
#include "av_tracker.h"
#include "av_visualizer.h"
#include "files.h"
#include "lib64/sid_render.h"
#include "libdesktop/platform/audio.h"
#include "libdesktop/sys/atomic.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/listing.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/transfer.h"
#include "libdesktop/text/strings.h"
#include "libdesktop/text/wildcard.h"
#include "libdesktop/ui/snapshot.h"
#include "media_edit.h"
#include "model.h"
#include "model_display.h"
#include "model_items.h"
#include "test_fixtures.h"
#include "ui_c64.h"
#include "ui_document.h"
#include "ui_music.h"
#include "ui_sid.h"
#include "ui_tracker.h"
#include "view_edit.h"
#include "view_items.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* ---- Media fixture builders (MediaTests.h) ------------------------------------------------------------------- */

static void push_u16_le(iw3_array* b, uint16_t v)
{
	const uint8_t d[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
	(void)iw3_array_append(b, dd_view_of(d, 2));
}

static void push_u32_le(iw3_array* b, uint32_t v)
{
	push_u16_le(b, (uint16_t)v);
	push_u16_le(b, (uint16_t)(v >> 16));
}

static void push_tag(iw3_array* b, const char* tag)
{
	(void)iw3_array_append(b, dd_view_of((const uint8_t*)tag, strlen(tag)));
}

static void push_chunk(iw3_array* b, const char* type, dd_view_u8 data)
{
	push_tag(b, type);
	push_u32_le(b, (uint32_t)data.len);
	(void)iw3_array_append(b, data);
	if ((data.len & 1u) != 0)
	{
		const uint8_t z = 0;
		(void)iw3_array_append(b, dd_view_of(&z, 1));
	}
}

static void build_wave(iw3_array* out, bool voiced)
{
	iw3_array fmt;
	iw3_array_init(&fmt, sizeof(uint8_t));
	push_u16_le(&fmt, voiced ? 7 : 1);
	push_u16_le(&fmt, 1);
	push_u32_le(&fmt, 8000);
	push_u32_le(&fmt, voiced ? 8000 : 16000);
	push_u16_le(&fmt, voiced ? 1 : 2);
	push_u16_le(&fmt, voiced ? 8 : 16);
	if (voiced)
	{
		push_u16_le(&fmt, 0);
	}

	iw3_array contents;
	iw3_array_init(&contents, sizeof(uint8_t));
	push_tag(&contents, "WAVE");
	push_chunk(&contents, "fmt ", iw3_array_bytes(&fmt));

	if (voiced)
	{
		iw3_array fact;
		iw3_array_init(&fact, sizeof(uint8_t));
		push_u32_le(&fact, 8000);
		push_chunk(&contents, "fact", iw3_array_bytes(&fact));
		iw3_array_free(&fact);

		iw3_array tone;
		iw3_array_init(&tone, sizeof(uint8_t));
		for (size_t i = 0; i < 8000; ++i)
		{
			const uint8_t s = (i % 20 < 10) ? 0xB4 : 0x34;
			(void)iw3_array_append(&tone, dd_view_of(&s, 1));
		}
		push_chunk(&contents, "data", iw3_array_bytes(&tone));
		iw3_array_free(&tone);
	}
	else
	{
		iw3_array sil;
		iw3_array_init(&sil, sizeof(uint8_t));
		(void)iw3_array_reserve(&sil, 16000);
		for (size_t i = 0; i < 16000; ++i)
		{
			const uint8_t z = 0;
			(void)iw3_array_append(&sil, dd_view_of(&z, 1));
		}
		push_chunk(&contents, "data", iw3_array_bytes(&sil));
		iw3_array_free(&sil);
	}

	iw3_array_clear(out);
	push_chunk(out, "RIFF", iw3_array_bytes(&contents));
	iw3_array_free(&contents);
	iw3_array_free(&fmt);
}

typedef uint32_t avi_pixel_fn(uint32_t frame, int32_t x, int32_t y);

static uint32_t solid_avi_pixel(uint32_t frame, int32_t x, int32_t y)
{
	(void)frame;
	(void)x;
	(void)y;
	return UINT32_C(0x002244AA);
}

static uint32_t numbered_avi_pixel(uint32_t frame, int32_t x, int32_t y)
{
	(void)x;
	return (y < 8 ? UINT32_C(0x00224400) : UINT32_C(0x00884400)) | (frame * 16u);
}

static void build_avi(iw3_array* out, avi_pixel_fn* pixel)
{
	iw3_array header;
	iw3_array_init(&header, sizeof(uint8_t));
	static const uint32_t hdr_vals[14] = {100000u, 10240u, 0u, 0x10u, 10u, 0u, 1u, 1024u, 16u, 16u, 0u, 0u, 0u, 0u};
	for (size_t i = 0; i < 14; ++i)
	{
		push_u32_le(&header, hdr_vals[i]);
	}

	iw3_array stream;
	iw3_array_init(&stream, sizeof(uint8_t));
	push_tag(&stream, "vids");
	push_tag(&stream, "DIB ");
	push_u32_le(&stream, 0);
	push_u16_le(&stream, 0);
	push_u16_le(&stream, 0);
	static const uint32_t st_vals[8] = {0u, 1u, 10u, 0u, 10u, 1024u, UINT32_C(0xFFFFFFFF), 0u};
	for (size_t i = 0; i < 8; ++i)
	{
		push_u32_le(&stream, st_vals[i]);
	}
	push_u16_le(&stream, 0);
	push_u16_le(&stream, 0);
	push_u16_le(&stream, 16);
	push_u16_le(&stream, 16);

	iw3_array format;
	iw3_array_init(&format, sizeof(uint8_t));
	push_u32_le(&format, 40);
	push_u32_le(&format, 16);
	push_u32_le(&format, 16);
	push_u16_le(&format, 1);
	push_u16_le(&format, 32);
	static const uint32_t fmt_vals[6] = {0u, 1024u, 0u, 0u, 0u, 0u};
	for (size_t i = 0; i < 6; ++i)
	{
		push_u32_le(&format, fmt_vals[i]);
	}

	iw3_array streams;
	iw3_array_init(&streams, sizeof(uint8_t));
	push_tag(&streams, "strl");
	push_chunk(&streams, "strh", iw3_array_bytes(&stream));
	push_chunk(&streams, "strf", iw3_array_bytes(&format));

	iw3_array headers;
	iw3_array_init(&headers, sizeof(uint8_t));
	push_tag(&headers, "hdrl");
	push_chunk(&headers, "avih", iw3_array_bytes(&header));
	push_chunk(&headers, "LIST", iw3_array_bytes(&streams));

	iw3_array movies;
	iw3_array index;
	iw3_array_init(&movies, sizeof(uint8_t));
	iw3_array_init(&index, sizeof(uint8_t));
	push_tag(&movies, "movi");

	for (uint32_t number = 0; number < 10; ++number)
	{
		iw3_array frame;
		iw3_array_init(&frame, sizeof(uint8_t));
		for (int32_t y = 15; y >= 0; --y)
		{
			for (int32_t x = 0; x < 16; ++x)
			{
				push_u32_le(&frame, pixel(number, x, y));
			}
		}
		push_tag(&index, "00db");
		push_u32_le(&index, 0x10);
		push_u32_le(&index, (uint32_t)movies.count);
		push_u32_le(&index, 1024);
		push_chunk(&movies, "00db", iw3_array_bytes(&frame));
		iw3_array_free(&frame);
	}

	iw3_array contents;
	iw3_array_init(&contents, sizeof(uint8_t));
	push_tag(&contents, "AVI ");
	push_chunk(&contents, "LIST", iw3_array_bytes(&headers));
	push_chunk(&contents, "LIST", iw3_array_bytes(&movies));
	push_chunk(&contents, "idx1", iw3_array_bytes(&index));

	iw3_array_clear(out);
	push_chunk(out, "RIFF", iw3_array_bytes(&contents));

	iw3_array_free(&contents);
	iw3_array_free(&index);
	iw3_array_free(&movies);
	iw3_array_free(&headers);
	iw3_array_free(&streams);
	iw3_array_free(&format);
	iw3_array_free(&stream);
	iw3_array_free(&header);
}

static uint32_t picture_pixel(const iw3_image* picture, int32_t x, int32_t y)
{
	const dd_image_view view = iw3_image_view(picture);
	if (view.pixels == NULL)
	{
		return 0;
	}
	const uint8_t* row = view.pixels + (ptrdiff_t)y * view.stride;
	uint32_t px = 0;
	memcpy(&px, row + (size_t)x * 4, sizeof px);
	return px & UINT32_C(0x00FFFFFF);
}

static void av_remove_tree(dd_string path)
{
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 4096);
	const dd_view_string paths = {&path, 1};
	sys_transfer_result res = {0};
	(void)sys_delete_items(paths, SYS_DELETE_PERMANENT, NULL, &scratch, &res, NULL);
	dd_arena_free(&scratch);
}

static size_t av_find_tag(dd_view_u8 bytes, const char tag[4])
{
	if (bytes.len < 4)
	{
		return SIZE_MAX;
	}
	for (size_t i = 0; i <= bytes.len - 4; ++i)
	{
		if (memcmp(bytes.p + i, tag, 4) == 0)
		{
			return i;
		}
	}
	return SIZE_MAX;
}

static bool av_write_bytes_cb(void* ctx, const iw3_staged_stream* stream)
{
	const iw3_array* bytes = (const iw3_array*)ctx;
	return stream->write(stream->ctx, 0, iw3_array_bytes(bytes));
}

static dd_status av_remux_staged(dd_string source, dd_string destination, dd_string ext,
                                 const iw3_file_snapshot* expected, const iw3_av_edits* edits, const iw3_cancel* cancel,
                                 uint32_t cancel_gen)
{
	char tmp_buf[IW3_PATH_CAP];
	const iw3_av_remux_result rr = iw3_av_remux_stage(source, destination, dd_slice_of(tmp_buf, sizeof tmp_buf), edits,
	                                                  cancel, cancel_gen);
	if (rr.status != IW3_AV_REMUX_DONE)
	{
		return rr.status == IW3_AV_REMUX_CANCELLED ? DD_CANCELLED : DD_IO;
	}
	const dd_string tmp = iw3_cs(tmp_buf);
	if (!dd_string_eq(sys_path_extension(tmp), ext))
	{
		(void)sys_path_delete(tmp, NULL);
		return DD_INVALID_ARGUMENT;
	}
	iw3_array bytes;
	iw3_array_init(&bytes, sizeof(uint8_t));
	const bool read_ok = iw3_test_read_bytes(tmp, &bytes);
	(void)sys_path_delete(tmp, NULL);
	if (!read_ok)
	{
		iw3_array_free(&bytes);
		return DD_IO;
	}
	const dd_status st = iw3_write_staged_file(destination, expected, av_write_bytes_cb, &bytes, NULL, NULL,
	                                           dd_slice_u8_make(NULL, 0), NULL);
	iw3_array_free(&bytes);
	return st;
}

/* ---- Player wait callbacks ----------------------------------------------------------------------------------- */

typedef struct player_wait_ctx
{
	iw3_av_player* player;
	iw3_playback_state want_state;
	int64_t want_pos;
	int32_t want_blue;
	bool need_picture;
	bool check_scrubbing;
	bool want_scrubbing;
} player_wait_ctx;

static int32_t player_blue(iw3_av_player* p)
{
	const iw3_image* pic = iw3_av_player_picture(p, NULL);
	int32_t b = -1;
	if (pic != NULL && pic->pixels.width == 16 && pic->pixels.height == 16)
	{
		b = (int32_t)(picture_pixel(pic, 0, 0) & 0xFFu);
	}
	if (pic != NULL)
	{
		iw3_image_release(pic);
	}
	return b;
}

static bool player_has_video_and_pic(void* raw)
{
	const player_wait_ctx* c = (const player_wait_ctx*)raw;
	const iw3_playback_status* st = iw3_av_player_status(c->player);
	const iw3_image* pic = iw3_av_player_picture(c->player, NULL);
	const bool ok = st != NULL && st->has_video && pic != NULL;
	if (pic != NULL)
	{
		iw3_image_release(pic);
	}
	return ok;
}

static bool player_has_pic(void* raw)
{
	const player_wait_ctx* c = (const player_wait_ctx*)raw;
	const iw3_image* pic = iw3_av_player_picture(c->player, NULL);
	const bool ok = pic != NULL;
	if (pic != NULL)
	{
		iw3_image_release(pic);
	}
	return ok;
}

static bool player_state_is(void* raw)
{
	const player_wait_ctx* c = (const player_wait_ctx*)raw;
	const iw3_playback_status* st = iw3_av_player_status(c->player);
	if (st == NULL || st->state != c->want_state)
	{
		return false;
	}
	if (c->need_picture && !player_has_pic(raw))
	{
		return false;
	}
	return true;
}

static bool player_seek_settled(void* raw)
{
	const player_wait_ctx* c = (const player_wait_ctx*)raw;
	const iw3_playback_status* st = iw3_av_player_status(c->player);
	if (st == NULL)
	{
		return false;
	}
	if (c->want_pos >= 0 && st->position != c->want_pos)
	{
		return false;
	}
	if (c->want_blue >= 0 && player_blue(c->player) != c->want_blue)
	{
		return false;
	}
	if (c->check_scrubbing && st->scrubbing != c->want_scrubbing)
	{
		return false;
	}
	return true;
}

static bool player_playing_from_start(void* raw)
{
	const player_wait_ctx* c = (const player_wait_ctx*)raw;
	const iw3_playback_status* st = iw3_av_player_status(c->player);
	return st != NULL && st->state == IW3_PLAYBACK_PLAYING && st->position < IW3_TICKS_PER_SECOND / 2;
}

static bool player_stopped_at_start(void* raw)
{
	const player_wait_ctx* c = (const player_wait_ctx*)raw;
	const iw3_playback_status* st = iw3_av_player_status(c->player);
	return st != NULL && st->state == IW3_PLAYBACK_STOPPED && st->position == 0 && player_blue(c->player) == 0;
}

static bool player_playing_or_error(void* raw)
{
	const player_wait_ctx* c = (const player_wait_ctx*)raw;
	const iw3_playback_status* st = iw3_av_player_status(c->player);
	return st != NULL && (st->state == IW3_PLAYBACK_PLAYING || st->state == IW3_PLAYBACK_ERROR);
}

/* A host whose UI posts are refused while *ctx is set, as a full mailbox refuses them. */
static dd_status refusing_host_queue_ui(void* ctx, const iw3_disposable_task* task, dd_view_u8 payload)
{
	if (sys_atomic_load_u32((const uint32_t*)ctx) != 0)
	{
		return DD_LIMIT;
	}
	return iw3_ui_post_disposable(task, payload);
}

static void count_status_cb(void* ctx, const iw3_playback_status* status)
{
	(void)status;
	size_t* callbacks = (size_t*)ctx;
	*callbacks += 1;
}

/* ---- Media tests (MediaTests.h) ------------------------------------------------------------------------------ */

static void test_media_unavailable(dd_test* t, dd_string root, dd_string video, dd_string image_path)
{
	iw3_test_without_system_media_begin();
	iw3_test_check_unavailable_injection(t);

	iw3_media_info info;
	iw3_media_probe(video, NULL, 0, &info);
	iw3_check(t, info.has_video && !info.has_audio && info.duration == IW3_TICKS_PER_SECOND,
	          "media metadata works without Media Foundation");
	iw3_media_info_free(&info);

	const iw3_image* poster_img = iw3_media_poster(video, 8, 8, NULL, 0);
	iw3_check(t, poster_img != NULL && poster_img->pixels.width == 8 && poster_img->pixels.height == 8,
	          "the bundled decoder produces video posters without Media Foundation");
	if (poster_img != NULL)
	{
		iw3_image_release(poster_img);
	}

	const iw3_item_metadata props = iw3_read_metadata(video);
	iw3_check(t, props.has_size && props.has_duration && props.media_error.len == 0,
	          "file properties still report the media duration without Media Foundation");

	const uint32_t img_px[4] = {UINT32_C(0xFF112233), UINT32_C(0xFF224466), UINT32_C(0xFF335577), UINT32_C(0xFF446688)};
	iw3_image* img = iw3_image_create(DD_PIXEL_BGRA8, 2, 2);
	if (img != NULL)
	{
		memcpy(img->pixels.pixels, img_px, sizeof img_px);
	}
	const iw3_file_encode_params defaults = iw3_file_encode_params_default();
	iw3_check(t,
	          img != NULL && iw3_save_image(img, image_path, IW3_SAVE_PNG, &defaults, true, NULL, NULL, NULL,
	                                        dd_slice_u8_make(NULL, 0)),
	          "PNG saving does not depend on optional Windows media components");
	const iw3_image* decoded = iw3_load_image(image_path);
	iw3_check(t,
	          decoded != NULL && decoded->pixels.width == 2 && decoded->pixels.height == 2 &&
	              memcmp(decoded->pixels.pixels, img_px, sizeof img_px) == 0,
	          "ordinary PNG images still decode when the media backend is unavailable");
	if (decoded != NULL)
	{
		iw3_image_release(decoded);
	}
	if (img != NULL)
	{
		iw3_image_release(img);
	}

	iw3_array scanned;
	iw3_array_init(&scanned, sizeof(iw3_folder_item));
	(void)iw3_scan_folder_items(root, NULL, 0, NULL, NULL, &scanned, NULL);
	size_t dur_count = 0;
	for (size_t i = 0; i < scanned.count; ++i)
	{
		const iw3_folder_item* fi = (const iw3_folder_item*)iw3_array_at(&scanned, i);
		if (fi->has_duration)
		{
			++dur_count;
		}
	}
	iw3_check(t, scanned.count == 4 && dur_count == 2,
	          "folder browsing still sorts media durations without Media Foundation");
	iw3_array_free(&scanned);

	size_t callbacks = 0;
	iw3_av_player* player = iw3_av_player_create((iw3_av_host){0}, count_status_cb, &callbacks);
	iw3_check(t, player != NULL, "the playback UI can exist without loading optional media DLLs");
	if (player != NULL)
	{
		iw3_av_player_open(player, video, NULL);
		player_wait_ctx w = {.player = player};
		iw3_check(t, iw3_test_wait_until(player_has_video_and_pic, &w, 3000),
		          "the transport no longer refuses a supported clip when Windows codecs are unavailable");
		iw3_av_player_play(player);
		iw3_av_player_pause(player);
		iw3_av_player_stop(player);
		iw3_av_player_volume(player, 0.5f);
		iw3_av_player_close(player);
		const size_t closed_cb = callbacks;
		(void)iw3_test_wait_until(NULL, NULL, 150);
		const iw3_playback_status* st = iw3_av_player_status(player);
		iw3_check(t, st != NULL && st->state == IW3_PLAYBACK_CLOSED && callbacks == closed_cb,
		          "closing bundled playback drops stale reports and releases the session");
		iw3_av_player_destroy(player);
	}

	iw3_test_without_system_media_end();
}

static void test_media_decoder(dd_test* t, dd_string frames, dd_string audio, dd_string broken)
{
	iw3_media_decoder* video = iw3_media_decoder_create();
	int64_t video_dur = 0;
	iw3_check(t,
	          video != NULL && iw3_media_decoder_open(video, frames, NULL, 0) && iw3_media_decoder_has_video(video) &&
	              !iw3_media_decoder_has_audio(video) && iw3_media_decoder_can_seek(video) &&
	              iw3_media_decoder_duration(video, &video_dur) && video_dur == IW3_TICKS_PER_SECOND,
	          "the playback decoder opens a video without a window");

	iw3_media_video_frame frame;
	iw3_media_video_frame_init(&frame);
	const iw3_media_read_result first = iw3_media_decoder_read_video(video, &frame);
	iw3_check(t,
	          first == IW3_MEDIA_READ_SAMPLE && frame.picture != NULL && frame.time == 0 &&
	              frame.picture->pixels.width == 16 && frame.picture->pixels.height == 16 &&
	              frame.picture->pixels.format == DD_PIXEL_BGRX8,
	          "the first video frame decodes to an opaque 16 x 16 picture at time zero");
	iw3_check(t,
	          first == IW3_MEDIA_READ_SAMPLE && picture_pixel(frame.picture, 3, 0) == UINT32_C(0x00224400) &&
	              picture_pixel(frame.picture, 3, 15) == UINT32_C(0x00884400),
	          "a bottom-up source decodes top down, with its colours intact");

	const iw3_image* reused = frame.picture;
	int32_t count = (first == IW3_MEDIA_READ_SAMPLE) ? 1 : 0;
	while (iw3_media_decoder_read_video(video, &frame) == IW3_MEDIA_READ_SAMPLE && count < 20)
	{
		++count;
	}
	iw3_check(t, count == 10 && frame.picture == reused,
	          "every frame decodes into the picture handed back, and the stream then ends");
	iw3_media_video_frame_free(&frame);

	iw3_media_video_frame_init(&frame);
	const bool sought = iw3_media_decoder_seek(video, IW3_TICKS_PER_SECOND * 55 / 100);
	iw3_check(t,
	          sought && iw3_media_decoder_read_video(video, &frame) == IW3_MEDIA_READ_SAMPLE &&
	              frame.time == IW3_TICKS_PER_SECOND / 2 &&
	              picture_pixel(frame.picture, 0, 0) == (UINT32_C(0x00224400) | (5u * 16u)),
	          "a seek lands on the frame showing at the time asked for");
	iw3_media_video_frame_free(&frame);
	iw3_media_decoder_destroy(video);

	iw3_media_video_reader* previews = iw3_media_video_reader_create();
	const bool prev_open = previews != NULL &&
	                       iw3_media_video_reader_open(previews, frames, NULL, 0, -1, -1, (iw3_video_output){0});
	const iw3_image* p55 = prev_open ? iw3_media_picture_at(previews, IW3_TICKS_PER_SECOND * 55 / 100, (ld_size){8, 8},
	                                                        NULL, 0)
	                                 : NULL;
	const iw3_image* p15 = prev_open ? iw3_media_picture_at(previews, IW3_TICKS_PER_SECOND * 15 / 100, (ld_size){8, 8},
	                                                        NULL, 0)
	                                 : NULL;
	const iw3_image* p5 = prev_open ? iw3_media_picture_at(previews, IW3_TICKS_PER_SECOND * 5, (ld_size){8, 8}, NULL, 0)
	                                : NULL;
	iw3_check(t,
	          prev_open && p55 != NULL && (picture_pixel(p55, 0, 0) & 0xFFu) == 5u * 16u && p15 != NULL &&
	              (picture_pixel(p15, 0, 0) & 0xFFu) == 1u * 16u && p5 != NULL &&
	              (picture_pixel(p5, 0, 0) & 0xFFu) == 9u * 16u,
	          "the scrubber's preview is the frame showing at a time, back or forward, and the last one after the end");
	if (p55 != NULL)
	{
		iw3_image_release(p55);
	}
	if (p15 != NULL)
	{
		iw3_image_release(p15);
	}
	if (p5 != NULL)
	{
		iw3_image_release(p5);
	}
	if (previews != NULL)
	{
		iw3_media_video_reader_destroy(previews);
	}

	iw3_media_decoder* sound = iw3_media_decoder_create();
	const iw3_media_audio_format fmt = {
		.sample_rate = 48000,
		.channels = 2,
		.channel_mask = 3,
		.format = IW3_MEDIA_SAMPLE_FLOAT32,
	};
	iw3_check(t,
	          sound != NULL && iw3_media_decoder_open(sound, audio, NULL, 0) && iw3_media_decoder_has_audio(sound) &&
	              !iw3_media_decoder_has_video(sound) && iw3_media_decoder_decode_audio(sound, &fmt),
	          "the playback decoder converts mono 8 kHz PCM to a 48 kHz stereo output format");
	uint64_t frames48k = 0;
	bool silent = true;
	bool starts_at_zero = false;
	iw3_media_audio_block block;
	iw3_media_audio_block_init(&block);
	const size_t frame_bytes = iw3_media_audio_format_frame_bytes(&fmt);
	for (int blocks = 0; blocks < 1000 && iw3_media_decoder_read_audio(sound, &block) == IW3_MEDIA_READ_SAMPLE;
	     ++blocks)
	{
		if (blocks == 0)
		{
			starts_at_zero = block.time == 0;
		}
		frames48k += block.samples.count / frame_bytes;
		for (size_t i = 0; i < block.samples.count; ++i)
		{
			if (block.samples.p[i] != 0)
			{
				silent = false;
				break;
			}
		}
	}
	iw3_media_audio_block_free(&block);
	iw3_check(t, starts_at_zero && silent && frames48k >= 47500 && frames48k <= 48500,
	          "one second of silence resamples to one second of output-rate frames");
	iw3_media_decoder_destroy(sound);

	iw3_media_decoder* damaged = iw3_media_decoder_create();
	iw3_check(t,
	          damaged != NULL && !iw3_media_decoder_open(damaged, broken, NULL, 0) &&
	              iw3_media_decoder_error(damaged).len != 0,
	          "the playback decoder refuses malformed media with a reason");
	iw3_media_decoder_destroy(damaged);

	iw3_test_without_system_media_begin();
	iw3_media_decoder* absent = iw3_media_decoder_create();
	iw3_check(t,
	          absent != NULL && iw3_media_decoder_open(absent, frames, NULL, 0) && iw3_media_decoder_has_video(absent),
	          "the playback decoder opens a supported video without Windows media components");
	iw3_media_decoder_destroy(absent);
	iw3_test_without_system_media_end();
}

static void test_media_playback(dd_test* t, dd_string frames, dd_string audio, dd_string broken)
{
	size_t callbacks = 0;
	iw3_av_player* player = iw3_av_player_create((iw3_av_host){0}, count_status_cb, &callbacks);
	iw3_check(t, player != NULL, "a player attaches for headless playback");
	if (player == NULL)
	{
		return;
	}

	iw3_av_player_open(player, frames, NULL);
	player_wait_ctx w = {.player = player, .want_state = IW3_PLAYBACK_PLAYING, .need_picture = true};
	const bool playing = iw3_test_wait_until(player_state_is, &w, 5000);
	const iw3_playback_status* st = iw3_av_player_status(player);
	iw3_check(t, playing && st != NULL && st->has_video && st->can_seek && st->duration == IW3_TICKS_PER_SECOND,
	          "video plays without a window, its frames decoded to pictures");
	if (!playing)
	{
		if (st != NULL)
		{
			iw3_test_emit_cstr(st->error);
		}
		iw3_test_emit_cstr("\n");
		iw3_av_player_destroy(player);
		return;
	}

	iw3_av_player_pause(player);
	w.want_state = IW3_PLAYBACK_PAUSED;
	w.need_picture = false;
	iw3_check(t, iw3_test_wait_until(player_state_is, &w, 2000), "playback pauses");

	iw3_av_player_seek(player, IW3_TICKS_PER_SECOND * 55 / 100, false);
	player_wait_ctx sw = {
		.player = player,
		.want_pos = IW3_TICKS_PER_SECOND * 55 / 100,
		.want_blue = 5 * 16,
	};
	const bool sought = iw3_test_wait_until(player_seek_settled, &sw, 2000);
	st = iw3_av_player_status(player);
	iw3_check(t, sought && st != NULL && st->state == IW3_PLAYBACK_PAUSED, "a paused seek shows the frame at its time");

	const int64_t paused_pos = st != NULL ? st->position : 0;
	(void)iw3_test_wait_until(NULL, NULL, 150);
	st = iw3_av_player_status(player);
	iw3_check(t, st != NULL && st->position == paused_pos && player_blue(player) == 5 * 16,
	          "a paused clock holds still");

	iw3_av_player_seek(player, IW3_TICKS_PER_SECOND * 25 / 100, true);
	sw.want_pos = -1;
	sw.want_blue = 2 * 16;
	const bool scrubbed = iw3_test_wait_until(player_seek_settled, &sw, 2000);
	st = iw3_av_player_status(player);
	iw3_check(t, scrubbed && st != NULL && st->scrubbing, "a scrub shows the frame it passes");

	iw3_av_player_seek(player, IW3_TICKS_PER_SECOND * 75 / 100, false);
	sw.want_pos = IW3_TICKS_PER_SECOND * 75 / 100;
	sw.want_blue = 7 * 16;
	sw.check_scrubbing = true;
	sw.want_scrubbing = false;
	const bool end_scrub = iw3_test_wait_until(player_seek_settled, &sw, 2000);
	st = iw3_av_player_status(player);
	iw3_check(t, end_scrub && st != NULL && st->state == IW3_PLAYBACK_PAUSED,
	          "the seek that ends a scrub finds its frame exactly, still paused");

	iw3_av_player_seek(player, IW3_TICKS_PER_SECOND * 55 / 100, false);
	sw.want_pos = -1;
	sw.want_blue = 5 * 16;
	sw.check_scrubbing = false;
	(void)iw3_test_wait_until(player_seek_settled, &sw, 2000);

	iw3_av_player_play(player);
	w.want_state = IW3_PLAYBACK_ENDED;
	const bool ended = iw3_test_wait_until(player_state_is, &w, 3000);
	st = iw3_av_player_status(player);
	iw3_check(t, ended && st != NULL && st->position == IW3_TICKS_PER_SECOND && player_blue(player) == 9 * 16,
	          "playback resumes and ends on the last frame at the media's duration");

	iw3_av_player_play(player);
	iw3_check(t, iw3_test_wait_until(player_playing_from_start, &w, 2000),
	          "Play after the end starts again from the beginning");

	iw3_av_player_stop(player);
	iw3_check(t, iw3_test_wait_until(player_stopped_at_start, &w, 2000), "Stop rewinds to the first frame");

	iw3_av_open_options from = {.autoplay = false, .has_start = true, .start = IW3_TICKS_PER_SECOND * 35 / 100};
	iw3_av_player_open(player, frames, &from);
	w.want_state = IW3_PLAYBACK_READY;
	const bool ready = iw3_test_wait_until(player_state_is, &w, 3000);
	st = iw3_av_player_status(player);
	iw3_check(t,
	          ready && st != NULL && st->position == IW3_TICKS_PER_SECOND * 35 / 100 && player_blue(player) == 3 * 16,
	          "a file opens paused where it is asked to start");

	iw3_av_player_close(player);
	const size_t closed_cb = callbacks;
	(void)iw3_test_wait_until(NULL, NULL, 150);
	st = iw3_av_player_status(player);
	iw3_check(t, st != NULL && st->state == IW3_PLAYBACK_CLOSED && !player_has_pic(&w) && callbacks == closed_cb,
	          "close stops the worker and drops its late reports");

	iw3_av_player_volume(player, 0.0f);
	w.need_picture = false;
	iw3_av_player_open(player, audio, NULL);
	pf_audio_device devs[8];
	size_t dev_count = 0;
	(void)pf_audio_devices((pf_audio_device_slice){devs, 8}, &dev_count);
	if (dev_count == 0)
	{
		w.want_state = IW3_PLAYBACK_ERROR;
		const bool err = iw3_test_wait_until(player_state_is, &w, 5000);
		st = iw3_av_player_status(player);
		size_t err_at = 0;
		iw3_check(t, err && st != NULL && txt_ifind(iw3_cs(st->error), iw3_cs("audio output"), &err_at),
		          "sound with no audio output fails visibly");
		iw3_skip(t, "Audio output playback needs an audio endpoint.");
	}
	else
	{
		const bool settled = iw3_test_wait_until(player_playing_or_error, &w, 5000);
		st = iw3_av_player_status(player);
		iw3_check(t, settled && st != NULL && st->state == IW3_PLAYBACK_PLAYING && !st->has_video && st->has_duration,
		          "sound plays through the audio output");
		if (st != NULL && (!settled || st->state != IW3_PLAYBACK_PLAYING || st->has_video || !st->has_duration))
		{
			char detail[384];
			(void)snprintf(detail, sizeof detail, "Audio state %d, video %d, duration known %d: %.256s", (int)st->state,
			               (int)st->has_video, (int)st->has_duration, st->error);
			dd_test_note(t, detail);
		}
		w.want_state = IW3_PLAYBACK_ENDED;
		const bool audio_ended = iw3_test_wait_until(player_state_is, &w, 4000);
		st = iw3_av_player_status(player);
		iw3_check(t, audio_ended && st != NULL && st->position == st->duration,
		          "the audio output's clock carries sound to its end");
	}

	iw3_av_player_open(player, broken, NULL);
	w.want_state = IW3_PLAYBACK_ERROR;
	const bool failed = iw3_test_wait_until(player_state_is, &w, 5000);
	st = iw3_av_player_status(player);
	iw3_check(t, failed && st != NULL && st->error[0] != '\0', "asynchronous playback errors reach the UI state");

	iw3_av_player_open(player, audio, NULL);
	iw3_av_player_stop(player);
	st = iw3_av_player_status(player);
	iw3_check(t, st != NULL && (st->state == IW3_PLAYBACK_STOPPED || st->state == IW3_PLAYBACK_ERROR),
	          "Stop cancels a pending open without retaining an opening state");

	iw3_av_player_volume(player, -2.0f);
	st = iw3_av_player_status(player);
	iw3_check(t, st != NULL && st->volume == 0.0f, "negative volume is clamped");

	iw3_av_player_volume(player, 5.0f);
	st = iw3_av_player_status(player);
	iw3_check(t, st != NULL && st->volume == IW3_LOUDEST_VOLUME, "excess volume is clamped at 200%");

	iw3_av_player_close(player);
	iw3_av_player_destroy(player);

	/* Every report of a short clip is refused until it has ended: the session reports again once the mailbox takes
	   posts, so neither its final state nor its last picture is lost. */
	uint32_t refusing = 1;
	const iw3_av_host refuser = {.queue_ui = refusing_host_queue_ui, .ctx = &refusing};
	size_t refused_callbacks = 0;
	iw3_av_player* refused = iw3_av_player_create(refuser, count_status_cb, &refused_callbacks);
	if (refused != NULL)
	{
		iw3_av_player_open(refused, frames, NULL);
		(void)iw3_test_wait_until(NULL, NULL, 1600);
		sys_atomic_store_u32(&refusing, 0);
		player_wait_ctx rw = {.player = refused, .want_state = IW3_PLAYBACK_ENDED, .need_picture = true};
		iw3_check(t, iw3_test_wait_until(player_state_is, &rw, 3000),
		          "refused playback reports are sent again, so the player still learns the clip ended and shows it");
		iw3_av_player_close(refused);
		iw3_av_player_destroy(refused);
	}
}

static void test_media_edits(dd_test* t, dd_string audio, dd_string video, dd_string broken, dd_string root)
{
	iw3_section(t, "Packet-copy media editor and guarded publication");
	char res_buf[512];
	char avi_buf[512];
	char mov_buf[512];
	char can_buf[512];
	char bak_buf[512];
	(void)snprintf(res_buf, sizeof res_buf, "%.*s/cut-\xc3\xa9.wav", (int)root.len, (const char*)root.p);
	(void)snprintf(avi_buf, sizeof avi_buf, "%.*s/copied.avi", (int)root.len, (const char*)root.p);
	(void)snprintf(mov_buf, sizeof mov_buf, "%.*s/turned.mov", (int)root.len, (const char*)root.p);
	(void)snprintf(can_buf, sizeof can_buf, "%.*s/cancelled.wav", (int)root.len, (const char*)root.p);
	(void)snprintf(bak_buf, sizeof bak_buf, "%.*s/cut-\xc3\xa9-original.wav", (int)root.len, (const char*)root.p);

	const dd_string result_path = iw3_cs(res_buf);
	const dd_string avi_copy = iw3_cs(avi_buf);
	const dd_string mov_copy = iw3_cs(mov_buf);
	const dd_string cancelled_path = iw3_cs(can_buf);
	const dd_string original_backup = iw3_cs(bak_buf);

	uint8_t orig_digest[32];
	const bool has_orig_digest = iw3_file_digest(audio, NULL, 0, orig_digest);

	iw3_av_edit_plan info;
	iw3_av_edit_plan_init(&info);
	iw3_av_plan_edits(audio, iw3_cs(".wav"), &info);
	iw3_check(t,
	          info.readable && info.has_audio && !info.has_video && info.can_edit && fabs(info.duration - 1.0) < 0.05,
	          "FFmpeg identifies a one-second PCM input without using Windows playback");

	const iw3_av_edits trim = {.end = 0.5};
	const iw3_file_snapshot empty_snap = {0};
	const dd_status written = av_remux_staged(audio, result_path, iw3_cs(".wav"), &empty_snap, &trim, NULL, 0);
	iw3_av_edit_plan trimmed;
	iw3_av_edit_plan_init(&trimmed);
	iw3_av_plan_edits(result_path, iw3_cs(".wav"), &trimmed);
	uint8_t after_digest[32];
	const bool same_orig = has_orig_digest && iw3_file_digest(audio, NULL, 0, after_digest) &&
	                       memcmp(orig_digest, after_digest, 32) == 0;
	iw3_check(t,
	          written == DD_OK && trimmed.has_audio && trimmed.duration >= 0.45 && trimmed.duration < 0.75 && same_orig,
	          "trim produces a shorter playable PCM copy and leaves source bytes untouched");
	iw3_av_edit_plan_free(&trimmed);

	uint8_t copied_digest[32];
	const bool has_copied_digest = iw3_file_digest(result_path, NULL, 0, copied_digest);
	const iw3_av_edits empty_draft = {0};
	uint8_t check_digest[32];
	iw3_check(t,
	          has_copied_digest &&
	              av_remux_staged(audio, result_path, iw3_cs(".wav"), &empty_snap, &empty_draft, NULL, 0) != DD_OK &&
	              iw3_file_digest(result_path, NULL, 0, check_digest) && memcmp(copied_digest, check_digest, 32) == 0,
	          "Save As refuses an occupied name without changing its bytes");

	iw3_cancel cancel = {0};
	const uint32_t gen = iw3_cancel_begin(&cancel);
	(void)iw3_cancel_begin(&cancel);
	sys_file_info dummy_info;
	iw3_check(t,
	          av_remux_staged(audio, cancelled_path, iw3_cs(".wav"), &empty_snap, &trim, &cancel, gen) != DD_OK &&
	              sys_path_info(cancelled_path, &dummy_info, NULL) != DD_OK,
	          "a cancelled media save publishes no file");

	iw3_check(t,
	          av_remux_staged(broken, cancelled_path, iw3_cs(".wav"), &empty_snap, &empty_draft, NULL, 0) != DD_OK &&
	              sys_path_info(cancelled_path, &dummy_info, NULL) != DD_OK,
	          "unreadable media does not publish an apparent successful copy");

	iw3_av_edit_plan avi_plan;
	iw3_av_edit_plan_init(&avi_plan);
	const dd_status avi_st = av_remux_staged(video, avi_copy, iw3_cs(".avi"), &empty_snap, &empty_draft, NULL, 0);
	iw3_av_plan_edits(avi_copy, iw3_cs(".avi"), &avi_plan);
	uint8_t vid_digest[32];
	iw3_check(t, avi_st == DD_OK && avi_plan.has_video && iw3_file_digest(video, NULL, 0, vid_digest),
	          "video packets survive a complete AVI rebuild without an encoder");
	iw3_av_edit_plan_free(&avi_plan);

	const iw3_av_edits turn = {.quarter_turns = 1, .index_first = true};
	const dd_status mov_written = av_remux_staged(video, mov_copy, iw3_cs(".mov"), &empty_snap, &turn, NULL, 0);
	iw3_array atoms;
	iw3_array_init(&atoms, sizeof(uint8_t));
	(void)iw3_test_read_bytes(mov_copy, &atoms);
	const size_t moov = av_find_tag(iw3_array_bytes(&atoms), "moov");
	const size_t mdat = av_find_tag(iw3_array_bytes(&atoms), "mdat");
	iw3_av_edit_plan mov_plan;
	iw3_av_edit_plan_init(&mov_plan);
	iw3_av_plan_edits(mov_copy, iw3_cs(".mov"), &mov_plan);
	iw3_check(t, mov_written == DD_OK && mov_plan.has_video && moov != SIZE_MAX && mdat != SIZE_MAX && moov < mdat,
	          "the staged movie can be reopened after the index-first rotation copy");
	iw3_av_edit_plan_free(&mov_plan);
	iw3_array_free(&atoms);

	iw3_file_snapshot snap;
	memset(&snap, 0, sizeof snap);
	if (iw3_snapshot_file(result_path, &snap) && snap.exists)
	{
		uint8_t bak_digest[32];
		const dd_status rep_st = av_remux_staged(audio, result_path, iw3_cs(".wav"), &snap, &empty_draft, NULL, 0);
		iw3_av_edit_plan rep_plan;
		iw3_av_edit_plan_init(&rep_plan);
		iw3_av_plan_edits(result_path, iw3_cs(".wav"), &rep_plan);
		iw3_check(t,
		          rep_st == DD_OK && iw3_file_digest(original_backup, NULL, 0, bak_digest) &&
		              memcmp(bak_digest, copied_digest, 32) == 0 && fabs(rep_plan.duration - info.duration) < 0.05,
		          "explicit replacement keeps a verified byte-for-byte original beside it");
		iw3_av_edit_plan_free(&rep_plan);
	}
	iw3_av_edit_plan_free(&info);

	(void)sys_path_delete(result_path, NULL);
	(void)sys_path_delete(avi_copy, NULL);
	(void)sys_path_delete(mov_copy, NULL);
	(void)sys_path_delete(cancelled_path, NULL);
	(void)sys_path_delete(original_backup, NULL);
}

static void check_media_draft(dd_test* t, dd_string src, dd_string dst)
{
	const iw3_async_mode mode = iw3_async_mode_now();
	iw3_async_set_mode(IW3_ASYNC_DEFERRED);
	iw3_undo_history* previous = iw3_undo_set_history(NULL);
	iw3_edit_view_open_media(src, true);
	(void)iw3_async_drain(128);
	uint8_t before[32], after[32];
	const bool known = iw3_file_digest(src, NULL, 0, before);
	iw3_edit_view_trim(0.0, 0.2);
	iw3_edit_view_save_current();
	iw3_check(t, !iw3_edit_view_is_saving() && iw3_edit_view_can_play() && iw3_edit_view_has_changes(),
	          "without Session Undo, Save leaves playback and the draft intact");
	(void)iw3_async_drain(128);
	iw3_check(t, known && iw3_file_digest(src, NULL, 0, after) && memcmp(before, after, sizeof before) == 0,
	          "without Session Undo, Save does not replace the source");
	iw3_edit_view_undo();
	iw3_check(t, !iw3_edit_view_has_changes(), "Undo restores the whole recording");
	iw3_av_edit_plan plan;
	iw3_av_edit_plan_init(&plan);
	plan.can_edit = plan.can_rotate = plan.has_video = plan.readable = true;
	iw3_edit_view_set_av_plan_for_tests(&plan);
	iw3_av_edit_plan_free(&plan);
	iw3_edit_view_rotate_clockwise();
	iw3_edit_view_toggle_mute();
	iw3_check(t, iw3_edit_view_save_media_copy_for_tests(dst), "Save As can start without Session Undo");
	iw3_edit_view_cancel_save();
	(void)iw3_async_drain(128);
	const iw3_playback_status* playback = iw3_edit_view_playback_for_tests();
	iw3_check(t,
	          playback != NULL && playback->volume == 0.0f && iw3_edit_view_av_edits().quarter_turns == 1 &&
	              iw3_edit_view_can_undo(),
	          "cancel restores muted playback and keeps the rotated draft");
	iw3_edit_view_undo();
	iw3_check(t, !iw3_edit_view_has_changes(), "Undo removes the rotation");
	iw3_check(t, iw3_edit_view_save_media_copy_for_tests(dst), "a copy starts after cancellation");
	iw3_edit_view_trim(0.0, 0.3);
	(void)iw3_async_drain(128);
	sys_file_info info;
	iw3_check(t,
	          sys_path_info(dst, &info, NULL) == DD_OK && iw3_path_equal(iw3_edit_view_path(), src) &&
	              iw3_edit_view_av_edits().end == 0.3 && iw3_edit_view_can_undo() && iw3_edit_view_can_play(),
	          "a completed copy does not switch files or erase a newer trim");
	iw3_edit_view_reset();
	(void)iw3_async_drain(128);
	(void)iw3_undo_set_history(previous);
	iw3_async_set_mode(mode);
	(void)sys_path_delete(dst, NULL);
}

void iw3_test_media_stage(dd_test* t)
{
	uint8_t root_buf[512];
	const dd_string root = iw3_test_fixture_folder("iw30-stage", dd_slice_of(root_buf, sizeof root_buf));
	if (root.len == 0 || sys_dir_create(root, NULL) != DD_OK)
	{
		iw3_check(t, false, "the stage test needs its own directory");
		return;
	}
	char src[640], dst[640], neighbour[672], stage[IW3_PATH_CAP];
	snprintf(src, sizeof src, "%.*s/source.avi", (int)root.len, (const char*)root.p);
	snprintf(dst, sizeof dst, "%.*s/copy.avi", (int)root.len, (const char*)root.p);
	snprintf(neighbour, sizeof neighbour, "%s.iw3-tmp", dst);
	iw3_array avi;
	iw3_array_init(&avi, sizeof(uint8_t));
	build_avi(&avi, solid_avi_pixel);
	const bool ready = iw3_test_write_bytes(iw3_cs(src), iw3_array_bytes(&avi)) &&
	                   iw3_test_write_bytes(iw3_cs(neighbour), iw3_array_bytes(&avi));
	iw3_array_free(&avi);
	uint8_t before[32], after[32];
	const bool known = ready && iw3_file_digest(iw3_cs(neighbour), NULL, 0, before);
	const iw3_av_edits edits = {0};
	const iw3_av_remux_result result = iw3_av_remux_stage(iw3_cs(src), iw3_cs(dst), dd_slice_of(stage, sizeof stage),
	                                                      &edits, NULL, 0);
	iw3_check(t, result.status == IW3_AV_REMUX_DONE, "the editor stages an AVI using the chosen container");
	if (result.status == IW3_AV_REMUX_DONE)
	{
		iw3_av_edit_plan plan;
		iw3_av_edit_plan_init(&plan);
		iw3_av_plan_edits(iw3_cs(stage), iw3_string_empty(), &plan);
		iw3_check(t, plan.has_video && plan.can_edit, "the staged video reopens");
		iw3_av_edit_plan_free(&plan);
		(void)sys_path_delete(iw3_cs(stage), NULL);
	}
	const iw3_av_remux_result failed = iw3_av_remux_stage(iw3_cs(dst), iw3_cs(dst), dd_slice_of(stage, sizeof stage),
	                                                      &edits, NULL, 0);
	iw3_check(t,
	          failed.status == IW3_AV_REMUX_FAILED && known && iw3_file_digest(iw3_cs(neighbour), NULL, 0, after) &&
	              memcmp(before, after, sizeof before) == 0,
	          "failure leaves the existing neighbour intact");
	check_media_draft(t, iw3_cs(src), iw3_cs(dst));
	(void)sys_path_delete(iw3_cs(src), NULL);
	(void)sys_path_delete(iw3_cs(neighbour), NULL);
	iw3_check(t, sys_dir_remove(root, NULL) == DD_OK, "no unfinished output remains");
}

static void test_mpl2_cues(dd_test* t)
{
	const int64_t second = IW3_TICKS_PER_SECOND;
	iw3_array cues;
	iw3_array_init(&cues, sizeof(iw3_media_subtitle_event));
	const dd_string text = iw3_cs(
		"[10][25]/Slanted|Upright\n[30][]Missing end\n[40][35]Earlier end\n[50][bad]Bad end\n");
	iw3_parse_subtitles(dd_string_bytes(text), iw3_cs("mpl2"), 25.0, &cues);
	const iw3_media_subtitle_event* c = (const iw3_media_subtitle_event*)cues.p;
	iw3_check(t,
	          cues.count == 3 && c[0].start == second && c[0].end == second * 5 / 2 &&
	              dd_string_eq(c[0].text, iw3_cs("Slanted\nUpright")),
	          "MPL2 times are tenths and text preserves line breaks");
	iw3_check(t,
	          cues.count == 3 && c[1].start == 3 * second && c[1].end == 8 * second && c[2].start == 4 * second &&
	              c[2].end == 9 * second,
	          "MPL2 gives missing and earlier end times five seconds, but skips malformed times");
	iw3_array_free(&cues);
}

void iw3_test_subtitle_sidecar_offers(dd_test* t)
{
	iw3_section(t, "Subtitle sidecar lists and MPL2 cues");
	const dd_string video = iw3_cs("films/Movie.mkv");
	iw3_array found;
	iw3_array_init(&found, sizeof(iw3_subtitle_offer));
	iw3_sidecar_subtitle_offers(video, iw3_cs("Movie.en.forced.srt, \t\"Movie.srt\";Movie.idx\r\nMovie.sub,info.txt"),
	                            &found);
	const iw3_subtitle_offer* f = (const iw3_subtitle_offer*)found.p;
	iw3_check(t,
	          found.count == 2 && dd_string_eq(f[0].title, iw3_cs("Movie.en.forced.srt")) &&
	              dd_string_eq(f[0].language, iw3_cs("en")) && f[0].forced &&
	              dd_string_eq(f[1].title, iw3_cs("Movie.idx")),
	          "mixed separators preserve order and forced language, quotes are literal, and IDX takes precedence");

	const dd_string prefix = iw3_cs("Movie.en.srt;");
	const dd_string last = iw3_cs("Movie.sub");
	const dd_string tail = iw3_cs("\tMovie.idx,Movie.de.srt");
	uint8_t list[127 * sizeof("Movie.en.srt;") + sizeof("Movie.sub\tMovie.idx,Movie.de.srt")];
	size_t len = 0;
	for (size_t i = 0; i < 127; ++i)
	{
		memcpy(list + len, prefix.p, prefix.len);
		len += prefix.len;
	}
	memcpy(list + len, last.p, last.len);
	len += last.len;
	memcpy(list + len, tail.p, tail.len);

	for (size_t extra = 0; extra <= 1; ++extra)
	{
		iw3_array_clear(&found);
		iw3_sidecar_subtitle_offers(video, dd_string_make(list, len + extra * tail.len), &found);
		f = (const iw3_subtitle_offer*)found.p;
		iw3_check(t,
		          found.count == 128 && dd_string_eq(f[0].title, iw3_cs("Movie.en.srt")) &&
		              dd_string_eq(f[127].title, last),
		          extra == 0 ? "exactly 128 names fit" : "only the first 128 names count, including for IDX pairing");
	}
	iw3_array_free(&found);
	test_mpl2_cues(t);
}

static void test_subtitle_files(dd_test* t)
{
	const int64_t second = IW3_TICKS_PER_SECOND;
	const dd_string names[11] = {
		iw3_cs("Movie.mkv"),  iw3_cs("Movie.srt"),          iw3_cs("Movie.en.forced.srt"), iw3_cs("Movie.English.vtt"),
		iw3_cs("Movie.idx"),  iw3_cs("Movie.sub"),          iw3_cs("Movie.de.sup"),        iw3_cs("Other.srt"),
		iw3_cs("Johnny.mkv"), iw3_cs("Johnny.English.mkv"), iw3_cs("Johnny.English.srt"),
	};
	uint8_t (*const paths)[5][IW3_PATH_CAP] = dd_alloc(t->alloc, sizeof *paths);
	iw3_check(t, paths != NULL, "subtitle fixture path storage is available");
	if (paths == NULL)
	{
		return;
	}
	const dd_string movie_p = iw3_test_fixture_path("films\\Movie.mkv", dd_slice_of((*paths)[0], IW3_PATH_CAP));
	const dd_string exp_en_forced = iw3_test_fixture_path("films\\Movie.en.forced.srt",
	                                                      dd_slice_of((*paths)[1], IW3_PATH_CAP));
	const dd_string exp_srt = iw3_test_fixture_path("films\\Movie.srt", dd_slice_of((*paths)[2], IW3_PATH_CAP));
	const dd_string johnny_p = iw3_test_fixture_path("films\\Johnny.mkv", dd_slice_of((*paths)[3], IW3_PATH_CAP));
	const dd_string johnny_en_p = iw3_test_fixture_path("films\\Johnny.English.mkv",
	                                                    dd_slice_of((*paths)[4], IW3_PATH_CAP));

	iw3_array found;
	iw3_array_init(&found, sizeof(iw3_subtitle_offer));
	iw3_subtitle_files(movie_p, (dd_view_string){names, 11}, &found);
	const iw3_subtitle_offer* f = (const iw3_subtitle_offer*)found.p;
	iw3_check(t,
	          found.count == 5 && dd_string_eq(sys_path_file_name(f[0].choice.sidecar), iw3_cs("Movie.de.sup")) &&
	              dd_string_eq(f[0].language, iw3_cs("de")) && dd_string_eq(f[1].choice.sidecar, exp_en_forced) &&
	              dd_string_eq(f[1].language, iw3_cs("en")) && f[1].forced &&
	              dd_string_eq(f[2].language, iw3_cs("English")) && !f[2].forced &&
	              dd_string_eq(sys_path_file_name(f[3].choice.sidecar), iw3_cs("Movie.idx")) &&
	              dd_string_eq(f[4].choice.sidecar, exp_srt) && f[4].language.len == 0,
	          "subtitle sidecars match the video name and offer a VobSub pair only once");

	iw3_array jfound;
	iw3_array_init(&jfound, sizeof(iw3_subtitle_offer));
	iw3_subtitle_files(johnny_p, (dd_view_string){names, 11}, &jfound);
	const bool j_empty = jfound.count == 0;
	iw3_array_clear(&jfound);
	iw3_subtitle_files(johnny_en_p, (dd_view_string){names, 11}, &jfound);
	iw3_check(t, j_empty && jfound.count == 1, "Johnny.English.srt is Johnny.English.mkv's, not Johnny.mkv's");
	iw3_array_free(&jfound);

	uint8_t nbuf0[IW3_LINE_CAP];
	uint8_t nbuf2[IW3_LINE_CAP];
	iw3_check(t,
	          found.count == 5 &&
	              dd_string_eq(iw3_subtitle_file_name(&f[1], dd_slice_of(nbuf0, sizeof nbuf0)),
	                           iw3_cs("English, forced \xc2\xb7 Movie.en.forced.srt")) &&
	              dd_string_eq(iw3_subtitle_file_name(&f[4], dd_slice_of(nbuf2, sizeof nbuf2)), iw3_cs("Movie.srt")),
	          "the streams menu names a subtitle file by its language and its name");
	iw3_array_free(&found);
	dd_free(t->alloc, paths, sizeof *paths);

	const iw3_subtitle_offer offers[3] = {
		{.choice = {.stream = 2}, .language = DD_STR("eng"), .forced = false},
		{.choice = {.stream = 3}, .language = DD_STR("eng"), .forced = true},
		{.choice = {.stream = -1, .sidecar = DD_STR("films/Movie.de.srt")}, .language = DD_STR("de"), .forced = false},
	};
	iw3_array offers_arr;
	iw3_array_init(&offers_arr, sizeof(iw3_subtitle_offer));
	(void)iw3_array_append(&offers_arr, dd_view_of((const uint8_t*)offers, sizeof offers));
	const iw3_subtitle_offer unnamed = {.choice = {.stream = -1, .sidecar = DD_STR("films/Movie.srt")}};
	iw3_array unnamed_arr;
	iw3_array_init(&unnamed_arr, sizeof(iw3_subtitle_offer));
	(void)iw3_array_append(&unnamed_arr, dd_view_of((const uint8_t*)&unnamed, sizeof unnamed));

	const iw3_subtitle_choice c_fre = iw3_choose_subtitles(&offers_arr, IW3_SUBTITLE_MODE_FOREIGN, iw3_cs("eng"),
	                                                       iw3_cs("fre"));
	const iw3_subtitle_choice c_eng = iw3_choose_subtitles(&offers_arr, IW3_SUBTITLE_MODE_FOREIGN, iw3_cs("eng"),
	                                                       iw3_cs("eng"));
	const iw3_subtitle_choice c_none = iw3_choose_subtitles(&offers_arr, IW3_SUBTITLE_MODE_FOREIGN, iw3_cs("eng"),
	                                                        iw3_string_empty());
	const iw3_subtitle_choice u_none = iw3_choose_subtitles(&unnamed_arr, IW3_SUBTITLE_MODE_FOREIGN, iw3_cs("eng"),
	                                                        iw3_string_empty());
	const iw3_subtitle_choice u_jpn = iw3_choose_subtitles(&unnamed_arr, IW3_SUBTITLE_MODE_FOREIGN, iw3_cs("eng"),
	                                                       iw3_cs("jpn"));
	iw3_check(t,
	          c_fre.stream == 2 && c_eng.stream == 3 && c_none.stream == 3 && iw3_subtitle_choice_is_none(&u_none) &&
	              !iw3_subtitle_choice_is_none(&u_jpn),
	          "English subtitles show by themselves for speech in another language");
	iw3_array_free(&offers_arr);
	iw3_array_free(&unnamed_arr);

	uint8_t lbuf[64];
	iw3_check(t,
	          iw3_same_language(iw3_cs("en"), iw3_cs("eng")) && iw3_same_language(iw3_cs("English"), iw3_cs("en-GB")) &&
	              iw3_same_language(iw3_cs("pt-BR"), iw3_cs("por")) && !iw3_same_language(iw3_cs("en"), iw3_cs("de")) &&
	              dd_string_eq(iw3_language_name(iw3_cs("fre"), dd_slice_of(lbuf, sizeof lbuf)), iw3_cs("French")) &&
	              iw3_language_name(iw3_cs("und"), dd_slice_of(lbuf, sizeof lbuf)).len == 0,
	          "a language's codes and its name are one language");

	iw3_array cues;
	iw3_array_init(&cues, sizeof(iw3_media_subtitle_event));
	const char* srt_in = "1\r\n00:00:01,000 --> 00:00:02,500\r\nHello <i>world</i>\r\n\r\n2\r\n"
						 "00:00:03,000 --> 00:00:04,000 X1:10\r\nSecond line\r\ncaf\xE9\r\n";
	iw3_parse_subtitles(dd_view_of((const uint8_t*)srt_in, strlen(srt_in)), iw3_cs(".srt"), 25.0, &cues);
	const iw3_media_subtitle_event* c = (const iw3_media_subtitle_event*)cues.p;
	iw3_check(t,
	          cues.count == 2 && c[0].start == second && c[0].end == second * 5 / 2 &&
	              dd_string_eq(c[0].text, iw3_cs("Hello world")) &&
	              dd_string_eq(c[1].text, iw3_cs("Second line\ncaf\xc3\xa9")),
	          "SubRip's cues are timed and their tags taken out, read as Windows-1252 where not UTF-8");

	iw3_array_clear(&cues);
	const char* vtt_in =
		"WEBVTT\n\nNOTE timed --> not\n\nintro\n00:01.000 --> 00:02.000 line:0\n<v Joe>Fish &amp; chips</v>\n";
	iw3_parse_subtitles(dd_view_of((const uint8_t*)vtt_in, strlen(vtt_in)), iw3_cs("vtt"), 25.0, &cues);
	c = (const iw3_media_subtitle_event*)cues.p;
	const bool vtt_ok = cues.count == 1 && c[0].start == second && dd_string_eq(c[0].text, iw3_cs("Fish & chips"));

	const char* ascii_srt = "1\n00:00:01,000 --> 00:00:02,000\nHi\n";
	uint8_t wide[128];
	wide[0] = 0xFF;
	wide[1] = 0xFE;
	const size_t alen = strlen(ascii_srt);
	for (size_t i = 0; i < alen; ++i)
	{
		wide[2 + i * 2] = (uint8_t)ascii_srt[i];
		wide[2 + i * 2 + 1] = 0;
	}
	iw3_array_clear(&cues);
	iw3_parse_subtitles(dd_view_of(wide, 2 + alen * 2), iw3_cs("srt"), 25.0, &cues);
	c = (const iw3_media_subtitle_event*)cues.p;
	iw3_check(t, vtt_ok && cues.count == 1 && dd_string_eq(c[0].text, iw3_cs("Hi")),
	          "WebVTT's notes are passed over and its references read, and UTF-16 by its byte order mark");

	iw3_array_clear(&cues);
	const char* ass_in =
		"[Script Info]\nScriptType: v4.00+\n\n[Events]\nFormat: Layer, Start, End, Style, Name, "
		"MarginL, MarginR, MarginV, Effect, Text\nDialogue: 0,0:00:01.00,0:00:03.50,Top,,0,0,0,,"
		"{\\an8\\b1}Sign{\\b0}, with a comma\\Nand a line\nComment: 0,0:00:01.00,0:00:02.00,"
		"Default,,0,0,0,,unseen\nDialogue: 0,0:00:04.00,0:00:05.00,Default,,0,0,0,,{\\p1}m 0 0 l 9 9{\\p0}\n";
	iw3_parse_subtitles(dd_view_of((const uint8_t*)ass_in, strlen(ass_in)), iw3_cs("ass"), 25.0, &cues);
	c = (const iw3_media_subtitle_event*)cues.p;
	iw3_check(t,
	          cues.count == 1 && c[0].start == second && c[0].end == second * 7 / 2 &&
	              dd_string_eq(c[0].text, iw3_cs("Sign, with a comma\nand a line")),
	          "SubStation's lines keep their commas and breaks, without overrides, comments or drawings");

	iw3_array_clear(&cues);
	const char* smi_in = "<SAMI><BODY>\n<SYNC Start=1000><P Class=ENCC>One<br>two\n"
						 "<SYNC Start=2500><P Class=ENCC>&nbsp;\n<SYNC Start=3000><P>Three\n</BODY></SAMI>";
	iw3_parse_subtitles(dd_view_of((const uint8_t*)smi_in, strlen(smi_in)), iw3_cs("smi"), 25.0, &cues);
	c = (const iw3_media_subtitle_event*)cues.p;
	const bool smi_ok = cues.count == 2 && c[0].start == second && c[0].end == second * 5 / 2 &&
	                    dd_string_eq(c[0].text, iw3_cs("One\ntwo")) && dd_string_eq(c[1].text, iw3_cs("Three"));

	test_mpl2_cues(t);

	iw3_array_clear(&cues);
	const char* sub_in = "{1}{1}25\n{25}{50}{y:i}Frames|counted\n";
	iw3_parse_subtitles(dd_view_of((const uint8_t*)sub_in, strlen(sub_in)), iw3_cs("sub"), 25.0, &cues);
	c = (const iw3_media_subtitle_event*)cues.p;
	iw3_check(t,
	          smi_ok && cues.count == 1 && c[0].start == second && c[0].end == 2 * second &&
	              dd_string_eq(c[0].text, iw3_cs("Frames\ncounted")),
	          "SAMI's lines last to the next and MicroDVD's are timed in frames");

	iw3_array_free(&cues);
}

// Multiple paints of one playback position used to spend future FFT windows and amplify quiet passages.
void iw3_test_audio_visualizer(dd_test* t)
{
	const ld_rect large = iw3_music_visualizer_band((ld_rect){10, 20, 1930, 1100});
	const ld_rect wide = iw3_music_visualizer_band((ld_rect){0, 0, 3840, 2160});
	const ld_rect small = iw3_music_visualizer_band((ld_rect){0, 0, 500, 300});
	iw3_check(t,
	          large.left + large.right == 1940 && large.top + large.bottom == 1120 &&
	              large.right - large.left == wide.right - wide.left && large.right - large.left < 960 &&
	              small.left > 0 && small.top > 0 && small.right < 500 && small.bottom < 300 &&
	              large.right - large.left == 2 * (small.right - small.left) &&
	              large.bottom - large.top == 2 * (small.bottom - small.top),
	          "the spectrum grows in whole steps, centred with margins and capped on large screens");
	iw3_check(t,
	          iw3_music_visualizer_level(0, 0) == 0.0f && iw3_music_visualizer_level(5, 31) < 0.1f &&
	              iw3_music_visualizer_level(5, 0) > 0.0f && iw3_music_visualizer_level(250, 0) > 0.7f,
	          "quiet peaks stay low across the band");

	dd_arena arena;
	dd_arena_init_growable(&arena, t->alloc, 4096);
	draw_list list;
	draw_recorder rec = draw_list_begin(&list, &arena);
	const ui_paint_event paint = {.pixels = {10, 20, 1930, 1100}, .scale = 1.5f, .rec = &rec, .scratch = &arena};
	iw3_music_visualizer_paint(NULL, &paint, true);
	DD_EXPECT(t, draw_list_end(&rec) == DD_OK);
	const draw_cmd_view cmds = draw_list_commands(&list);
	if (DD_EXPECT(t, cmds.len > 0 && cmds.p[0].op == DRAW_OP_FILL_ROUNDED_RECT))
	{
		const ld_rect panel = cmds.p[0].p.rect.rect;
		iw3_check(t,
		          panel.left == large.left - 12 && panel.top == large.top - 12 && panel.right == large.right + 12 &&
		              panel.bottom == large.bottom + 12,
		          "the fullscreen background covers only the spectrum and its scaled padding");
	}
	dd_arena_free(&arena);

	iw3_audio_scope* scope = dd_alloc(t->alloc, sizeof *scope);
	if (!DD_EXPECT(t, scope != NULL))
	{
		return;
	}
	iw3_audio_scope_init(scope);
	float mono[IW3_AV_FFT_BUFFER_SIZE];
	for (size_t i = 0; i < IW3_AV_FFT_BUFFER_SIZE; ++i)
	{
		mono[i] = (float)sin(2.0 * 3.14159265358979323846 * (double)i / 32.0);
	}
	iw3_audio_scope_feed(scope, dd_view_of((const uint8_t*)mono, sizeof mono), 48000, 1, IW3_AUDIO_SCOPE_F32,
	                     IW3_TICKS_PER_SECOND);
	const int64_t before = IW3_TICKS_PER_SECOND + IW3_TICKS_PER_SECOND / 100;
	const int64_t after = IW3_TICKS_PER_SECOND + IW3_TICKS_PER_SECOND / 50;
	iw3_check(t,
	          !iw3_audio_scope_step(scope, before, 0.0) && !iw3_audio_scope_step(scope, before, 0.0) &&
	              iw3_audio_scope_at_rest(scope),
	          "the FFT window waits for the device clock to reach its centre");
	(void)iw3_audio_scope_step(scope, after, 0.0);
	const iw3_audio_scope_levels first = iw3_audio_scope_levels_get(scope);
	// The full-scale tone at bin 32 must retain its Hann gain through the float FFT path.
	const int32_t* edges = iw3_av_visualizer_frequency_scale();
	for (size_t i = 0; i < IW3_AV_VISUALIZER_BAR_COUNT; ++i)
	{
		if (edges[i] <= 32 && edges[i + 1] > 32)
		{
			DD_EXPECT(t, scope->spectrum.target.data[0][i] == 500 && scope->spectrum.target.data[1][i] == 500);
		}
	}
	(void)iw3_audio_scope_step(scope, after, 0.0);
	const iw3_audio_scope_levels second = iw3_audio_scope_levels_get(scope);
	iw3_check(t, !iw3_audio_scope_at_rest(scope) && memcmp(first.data, second.data, sizeof first.data) == 0,
	          "a second screen sees the same beat without advancing it");
	for (int32_t i = 1; i <= 180; ++i)
	{
		(void)iw3_audio_scope_step(scope, after + (int64_t)i * IW3_TICKS_PER_SECOND / 120, 0.0);
	}
	iw3_check(t, iw3_audio_scope_at_rest(scope), "the spectrum decays all the way to silence at 120 Hz");

	int16_t samples[2 * IW3_AV_FFT_BUFFER_SIZE];
	for (size_t i = 0; i < IW3_AV_FFT_BUFFER_SIZE; ++i)
	{
		const double phase = 6.28318530717958647692 * (double)i / (double)IW3_AV_FFT_BUFFER_SIZE;
		samples[2 * i] = (int16_t)(16384.0 * sin(5.0 * phase));
		samples[2 * i + 1] = (int16_t)(8192.0 * sin(480.0 * phase));
	}
	iw3_audio_scope_reset(scope);
	const dd_view_i16 stereo = {samples, 2 * IW3_AV_FFT_BUFFER_SIZE};
	DD_EXPECT(t, iw3_av_visualizer_update(&scope->spectrum, stereo, 48000, 0.0) == IW3_AV_FFT_BUFFER_SIZE);
	(void)iw3_av_visualizer_step(&scope->spectrum, 0.02);
	const iw3_av_visualizer_frame* target = &scope->spectrum.target;
	DD_EXPECT(t, target->data[0][4] == 250 && target->data[1][4] == 0);
	DD_EXPECT(t, target->data[1][31] == 125 && target->data[0][31] == 0);
	iw3_audio_scope_free(scope);
	dd_free(t->alloc, scope, sizeof *scope);
}

void iw3_test_media(dd_test* t)
{
	iw3_section(t, "Media metadata, posters, duration sorting, decoding and headless playback");
	iw3_test_check_media_imports(t);

	uint8_t dbuf[64];
	iw3_check(t,
	          dd_string_eq(iw3_media_duration_text(-1, dd_slice_of(dbuf, sizeof dbuf)), iw3_cs("0:00")) &&
	              dd_string_eq(iw3_media_duration_text(3661 * (int64_t)IW3_TICKS_PER_SECOND,
	                                                   dd_slice_of(dbuf, sizeof dbuf)),
	                           iw3_cs("1:01:01")),
	          "duration formatting clamps negatives");

	const double fr = iw3_media_frame_rate(30000, 1001);
	iw3_check(t,
	          fr > 29.97 && fr < 29.98 && iw3_media_frame_rate(25, 0) == 0.0 &&
	              iw3_media_frame_rate(UINT32_C(0xFFFFFFFF), 1) == 0.0,
	          "frame rates reject zero denominators and implausible malformed ratios");

	iw3_check(t,
	          iw3_av_seek_position(-1, 100) == 0 && iw3_av_seek_position(1001, 100) == 100 &&
	              iw3_av_seek_position(500, INT64_MAX) == INT64_MAX / 2,
	          "seek arithmetic remains bounded without signed overflow");

	iw3_check(t,
	          !iw3_av_can_play(IW3_PLAYBACK_CLOSED) && !iw3_av_can_play(IW3_PLAYBACK_OPENING) &&
	              !iw3_av_can_play(IW3_PLAYBACK_ERROR) && iw3_av_can_play(IW3_PLAYBACK_PAUSED) &&
	              iw3_av_can_play(IW3_PLAYBACK_ENDED),
	          "transport availability reflects completed lifecycle transitions");

	/* AudioScope visualizer bars */
	{
		const uint32_t rate = 48000;
		const double pi = 3.14159265358979323846;
		float win[IW3_AV_FFT_BUFFER_SIZE];
		float bars[IW3_AV_VISUALIZER_BAR_COUNT];

		for (size_t i = 0; i < IW3_AV_FFT_BUFFER_SIZE; ++i)
		{
			win[i] = 0.5f * (float)sin(2.0 * pi * 1500.0 * (double)i / (double)rate);
		}
		iw3_audio_scope_measure(dd_view_f32_make(win, IW3_AV_FFT_BUFFER_SIZE), bars);
		size_t low = 0;
		float low_level = bars[0];
		for (size_t i = 1; i < IW3_AV_VISUALIZER_BAR_COUNT; ++i)
		{
			if (bars[i] > low_level)
			{
				low_level = bars[i];
				low = i;
			}
		}

		for (size_t i = 0; i < IW3_AV_FFT_BUFFER_SIZE; ++i)
		{
			win[i] = 0.5f * (float)sin(2.0 * pi * 6000.0 * (double)i / (double)rate);
		}
		iw3_audio_scope_measure(dd_view_f32_make(win, IW3_AV_FFT_BUFFER_SIZE), bars);
		size_t high = 0;
		float high_level = bars[0];
		for (size_t i = 1; i < IW3_AV_VISUALIZER_BAR_COUNT; ++i)
		{
			if (bars[i] > high_level)
			{
				high_level = bars[i];
				high = i;
			}
		}

		memset(win, 0, sizeof win);
		iw3_audio_scope_measure(dd_view_f32_make(win, IW3_AV_FFT_BUFFER_SIZE), bars);
		bool all_zero = true;
		for (size_t i = 0; i < IW3_AV_VISUALIZER_BAR_COUNT; ++i)
		{
			if (bars[i] != 0.0f)
			{
				all_zero = false;
			}
		}
		iw3_check(t, low_level > 0.5f && high_level > 0.5f && low < high && all_zero,
		          "a tone fills the visualizer's bars of its pitch, and silence none");

		iw3_audio_scope* scope = (iw3_audio_scope*)dd_alloc(t->alloc, sizeof(iw3_audio_scope));
		float* stereo = (float*)dd_alloc(t->alloc, sizeof(float) * 4096u * 2u);
		if (scope != NULL && stereo != NULL)
		{
			iw3_audio_scope_init(scope);
			for (size_t i = 0; i < 4096; ++i)
			{
				const float s = 0.5f * (float)sin(2.0 * pi * 1500.0 * (double)i / (double)rate);
				stereo[i * 2] = s;
				stereo[i * 2 + 1] = s;
			}
			const bool rested = iw3_audio_scope_at_rest(scope);
			iw3_audio_scope_feed(scope, dd_view_of((const uint8_t*)stereo, sizeof(float) * 4096u * 2u), rate, 2,
			                     IW3_AUDIO_SCOPE_F32, 0);
			for (int i = 0; i < 4; ++i)
			{
				(void)iw3_audio_scope_step(scope, IW3_TICKS_PER_SECOND / 20, 0.05);
			}
			const iw3_audio_scope_levels lvl = iw3_audio_scope_levels_get(scope);
			const bool rose = lvl.data[0][low] > 0.3f && lvl.data[1][low] > 0.3f;
			for (int i = 0; i < 60; ++i)
			{
				(void)iw3_audio_scope_step(scope, 2 * (int64_t)IW3_TICKS_PER_SECOND, 0.1);
			}
			iw3_check(t, rested && rose && iw3_audio_scope_at_rest(scope),
			          "the visualizer's bars rise to what is heard and fall once nothing more is");
			iw3_audio_scope_free(scope);
		}
		if (stereo != NULL)
		{
			dd_free(t->alloc, stereo, sizeof(float) * 4096u * 2u);
		}
		if (scope != NULL)
		{
			dd_free(t->alloc, scope, sizeof(iw3_audio_scope));
		}
	}

	/* Resume positions */
	{
		const int64_t second = IW3_TICKS_PER_SECOND;
		iw3_check(
			t,
			!iw3_should_resume_at(10 * second, 5 * second) && !iw3_should_resume_at(60 * second, 2 * second) &&
				iw3_should_resume_at(60 * second, 3 * second) && iw3_should_resume_at(60 * second, 54 * second) &&
				!iw3_should_resume_at(60 * second, 55 * second),
			"playback resumes only in what is over ten seconds long, from more than two seconds in and five before the end");

		iw3_resume_positions_reset();
		iw3_resume_positions_remember(iw3_cs("walk.mp4"), 30 * second, 60 * second);
		iw3_resume_positions_remember(iw3_cs("talk.mp4"), second, 60 * second);
		int64_t walk_pos = 0;
		int64_t talk_pos = 0;
		const bool kept = iw3_resume_positions_at(iw3_cs("walk.mp4"), 60 * second, &walk_pos) &&
		                  walk_pos == 30 * second &&
		                  !iw3_resume_positions_at(iw3_cs("talk.mp4"), 60 * second, &talk_pos) &&
		                  iw3_resume_positions_size() == 1;
		iw3_resume_positions_remember(iw3_cs("walk.mp4"), 58 * second, 60 * second);
		iw3_check(t,
		          kept && !iw3_resume_positions_at(iw3_cs("walk.mp4"), 60 * second, &walk_pos) &&
		              iw3_resume_positions_size() == 0,
		          "where a file stopped is kept to resume from, and forgotten once it is played through");
		iw3_resume_positions_reset();
	}

	/* Subtitle text markup stripping */
	{
		const char* srt_s = "<i>Hello</i>\r\nworld";
		const char* ass_s = "0,0,Default,,0,0,0,,{\\an8}Top\\Nline";
		const uint8_t timed[9] = {0, 5, 'H', 'e', 'l', 'l', 'o', 0, 0};
		const char* dvd_s = "picture";
		uint8_t b1[128];
		uint8_t b2[128];
		uint8_t b3[128];
		uint8_t b4[128];
		iw3_check(t,
		          dd_string_eq(iw3_media_subtitle_text(iw3_cs("subrip"),
		                                               dd_view_of((const uint8_t*)srt_s, strlen(srt_s)),
		                                               dd_slice_of(b1, sizeof b1)),
		                       iw3_cs("Hello\nworld")) &&
		              dd_string_eq(iw3_media_subtitle_text(iw3_cs("ass"),
		                                                   dd_view_of((const uint8_t*)ass_s, strlen(ass_s)),
		                                                   dd_slice_of(b2, sizeof b2)),
		                           iw3_cs("Top\nline")) &&
		              dd_string_eq(iw3_media_subtitle_text(iw3_cs("mov_text"), dd_view_of(timed, sizeof timed),
		                                                   dd_slice_of(b3, sizeof b3)),
		                           iw3_cs("Hello")) &&
		              iw3_media_subtitle_text(iw3_cs("dvd_subtitle"), dd_view_of((const uint8_t*)dvd_s, strlen(dvd_s)),
		                                      dd_slice_of(b4, sizeof b4))
		                      .len == 0,
		          "subtitles' text is read without its markup, and a picture subtitle is not read as text");
	}

	test_subtitle_files(t);

	/* Sequence end / advance */
	{
		iw3_sequence_end ended = {
			.playable = true,
			.media_ended = true,
			.can_next = true,
			.has_next = true,
		};
		const bool stops = iw3_av_advance(&ended) == IW3_ADVANCE_STOP;
		ended.auto_advance = true;
		iw3_check(t, stops && iw3_av_advance(&ended) == IW3_ADVANCE_NEXT,
		          "a clip that ends while browsing stops there, unless the next item is to follow it");

		iw3_sequence_end last = ended;
		last.has_next = false;
		last.has_wrapped = true;
		const bool last_stops = iw3_av_advance(&last) == IW3_ADVANCE_STOP;
		last.repeat = IW3_REPEAT_ALL;
		const bool wraps = iw3_av_advance(&last) == IW3_ADVANCE_NEXT;
		last.wrapped_is_current = true;
		iw3_check(t, last_stops && wraps && iw3_av_advance(&last) == IW3_ADVANCE_HOLD,
		          "after the last, Repeat all alone goes round to the first, or plays the only one again");

		ended.repeat = IW3_REPEAT_ONE;
		iw3_sequence_end photo = {
			.slideshow = true,
			.photo = true,
			.photo_elapsed = true,
			.can_next = true,
			.has_next = true,
		};
		iw3_check(t, iw3_av_advance(&ended) == IW3_ADVANCE_HOLD && iw3_av_advance(&photo) == IW3_ADVANCE_NEXT,
		          "Repeat one plays the same clip again, and a slideshow goes on whatever Continue says");
	}

	uint8_t root_buf[512];
	const dd_string root = iw3_test_fixture_folder("iw30-media-tests", dd_slice_of(root_buf, sizeof root_buf));
	const bool owned = root.len != 0 && sys_dir_create(root, NULL) == DD_OK;
	iw3_check(t, owned, "media tests own a unique folder of the run's own");
	if (!owned)
	{
		return;
	}

	char a_buf[512];
	char v_buf[512];
	char b_buf[512];
	char s_buf[512];
	char f_buf[512];
	char t_buf[512];
	(void)snprintf(a_buf, sizeof a_buf, "%.*s/tone.wav", (int)root.len, (const char*)root.p);
	(void)snprintf(v_buf, sizeof v_buf, "%.*s/poster.avi", (int)root.len, (const char*)root.p);
	(void)snprintf(b_buf, sizeof b_buf, "%.*s/broken.mp4", (int)root.len, (const char*)root.p);
	(void)snprintf(s_buf, sizeof s_buf, "%.*s/still.png", (int)root.len, (const char*)root.p);
	(void)snprintf(f_buf, sizeof f_buf, "%.*s/frames.avi", (int)root.len, (const char*)root.p);
	(void)snprintf(t_buf, sizeof t_buf, "%.*s/voiced.wav", (int)root.len, (const char*)root.p);

	const dd_string audio = iw3_cs(a_buf);
	const dd_string video = iw3_cs(v_buf);
	const dd_string broken = iw3_cs(b_buf);
	const dd_string still = iw3_cs(s_buf);
	const dd_string frames = iw3_cs(f_buf);
	const dd_string tone = iw3_cs(t_buf);

	iw3_array wav_bytes;
	iw3_array avi_bytes;
	iw3_array_init(&wav_bytes, sizeof(uint8_t));
	iw3_array_init(&avi_bytes, sizeof(uint8_t));
	build_wave(&wav_bytes, false);
	build_avi(&avi_bytes, solid_avi_pixel);
	const uint8_t broken_bytes[4] = {0, 1, 2, 3};
	iw3_check(t,
	          iw3_test_write_bytes(audio, iw3_array_bytes(&wav_bytes)) &&
	              iw3_test_write_bytes(video, iw3_array_bytes(&avi_bytes)) &&
	              iw3_test_write_bytes(broken, dd_view_of(broken_bytes, sizeof broken_bytes)),
	          "native PCM and uncompressed video fixtures are written");
	iw3_array_free(&wav_bytes);
	iw3_array_free(&avi_bytes);

	test_media_edits(t, audio, video, broken, root);
	test_media_unavailable(t, root, video, still);

	iw3_file_snapshot original;
	memset(&original, 0, sizeof original);
	const bool has_orig = iw3_snapshot_file(video, &original);

	iw3_media_info info;
	iw3_media_probe(audio, NULL, 0, &info);
	size_t pcm_at = 0;
	iw3_check(t,
	          info.error[0] == '\0' && info.has_audio && !info.has_video && info.has_duration &&
	              info.duration == IW3_TICKS_PER_SECOND && txt_ifind(info.codec, iw3_cs("PCM"), &pcm_at),
	          "PCM wave metadata reports one-second duration and native codec");
	iw3_media_info_free(&info);

	iw3_media_probe(video, NULL, 0, &info);
	iw3_check(t,
	          info.error[0] == '\0' && info.has_video && info.width == 16 && info.height == 16 && info.has_duration &&
	              info.duration == IW3_TICKS_PER_SECOND && info.frame_rate == 10.0 && info.codec.len != 0,
	          "AVI metadata reports dimensions, duration, frame rate and codec");
	iw3_media_info_free(&info);

	const iw3_image* poster = iw3_load_thumbnail(video, 8, 8);
	bool poster_ok = poster != NULL && poster->pixels.width == 8 && poster->pixels.height == 8;
	if (poster_ok)
	{
		for (int32_t y = 0; y < 8; ++y)
		{
			for (int32_t x = 0; x < 8; ++x)
			{
				const uint32_t px = picture_pixel(poster, x, y);
				if (px != UINT32_C(0x002244AA))
				{
					poster_ok = false;
					break;
				}
			}
		}
	}
	iw3_check(t, poster_ok, "video thumbnails contain scaled, opaque decoded poster pixels");
	if (poster != NULL)
	{
		iw3_image_release(poster);
	}

	iw3_media_probe(broken, NULL, 0, &info);
	const iw3_image* invalid_poster = iw3_media_poster(broken, 8, 8, NULL, 0);
	iw3_check(t, info.error[0] != '\0' && !info.has_video && !info.has_audio && invalid_poster == NULL,
	          "malformed media fails explicitly instead of inventing metadata or poster pixels");
	iw3_media_info_free(&info);
	if (invalid_poster != NULL)
	{
		iw3_image_release(invalid_poster);
	}
	iw3_media_probe(audio, NULL, 0, &info);
	iw3_check(t, info.has_audio, "a malformed media item does not poison the next decode");
	iw3_media_info_free(&info);

	const iw3_item_metadata file_info = iw3_read_metadata(video);
	iw3_check(t, file_info.has_duration && file_info.video_width == 16 && file_info.frame_rate == 10.0f,
	          "file properties expose the same native media information");

	iw3_cancel cancel = {0};
	const uint32_t cgen = iw3_cancel_begin(&cancel);
	(void)iw3_cancel_begin(&cancel);
	const iw3_image* cposter = iw3_media_poster(video, 8, 8, &cancel, cgen);
	iw3_media_probe(video, &cancel, cgen, &info);
	iw3_check(t, !info.has_video && cposter == NULL, "cancelled metadata and poster requests do not publish results");
	iw3_media_info_free(&info);
	if (cposter != NULL)
	{
		iw3_image_release(cposter);
	}

	if (iw3_test_file_identities_known())
	{
		iw3_file_snapshot now_snap;
		memset(&now_snap, 0, sizeof now_snap);
		iw3_check(t, has_orig && iw3_snapshot_file(video, &now_snap) && iw3_file_snapshot_eq(&original, &now_snap),
		          "probing and poster decoding never modify their source file");
	}
	else
	{
		iw3_test_skip_without_identities(t, "Media source snapshots");
	}

	iw3_folder_item items[4];
	memset(items, 0, sizeof items);
	items[0].path = iw3_cs("unknown.wav");
	items[0].kind = IW3_ITEM_AUDIO;
	items[1].path = iw3_cs("clip10.wav");
	items[1].kind = IW3_ITEM_AUDIO;
	items[1].has_duration = true;
	items[1].duration = 20;
	items[2].path = iw3_cs("folder");
	items[2].kind = IW3_ITEM_FOLDER;
	items[3].path = iw3_cs("clip2.wav");
	items[3].kind = IW3_ITEM_AUDIO;
	items[3].has_duration = true;
	items[3].duration = 10;

	iw3_array sort_arr;
	iw3_array_init(&sort_arr, sizeof(iw3_folder_item));
	(void)iw3_array_append(&sort_arr, dd_view_of((const uint8_t*)items, sizeof items));
	iw3_sort_items(&sort_arr, IW3_SORT_DURATION, true);
	const iw3_folder_item* si = (const iw3_folder_item*)sort_arr.p;
	iw3_check(t, si[0].kind == IW3_ITEM_FOLDER && si[1].duration == 10 && si[2].duration == 20 && !si[3].has_duration,
	          "duration sort keeps folders first and unknowns last");
	iw3_sort_items(&sort_arr, IW3_SORT_DURATION, false);
	si = (const iw3_folder_item*)sort_arr.p;
	iw3_check(t, si[0].kind == IW3_ITEM_FOLDER && si[1].duration == 20 && si[2].duration == 10 && !si[3].has_duration,
	          "descending duration preserves missing-value policy");
	iw3_array_free(&sort_arr);

	iw3_array scanned;
	iw3_array_init(&scanned, sizeof(iw3_folder_item));
	(void)iw3_scan_folder_items(root, NULL, 0, NULL, NULL, &scanned, NULL);
	size_t dur_count = 0;
	for (size_t i = 0; i < scanned.count; ++i)
	{
		const iw3_folder_item* fi = (const iw3_folder_item*)iw3_array_at(&scanned, i);
		if (fi->has_duration)
		{
			++dur_count;
		}
	}
	iw3_check(t, scanned.count == 4 && dur_count == 2, "folder scanning populates sortable media duration");
	iw3_array_free(&scanned);

	iw3_array frames_bytes;
	iw3_array_init(&frames_bytes, sizeof(uint8_t));
	build_avi(&frames_bytes, numbered_avi_pixel);
	iw3_check(t, iw3_test_write_bytes(frames, iw3_array_bytes(&frames_bytes)),
	          "a video fixture with numbered frames is written");
	iw3_array_free(&frames_bytes);

	test_media_decoder(t, frames, audio, broken);

	iw3_array tone_bytes;
	iw3_array_init(&tone_bytes, sizeof(uint8_t));
	build_wave(&tone_bytes, true);
	iw3_check(t, iw3_test_write_bytes(tone, iw3_array_bytes(&tone_bytes)), "a voiced G.711 test file is written");
	iw3_array_free(&tone_bytes);

	{
		iw3_test_without_system_media_begin();
		iw3_media_decoder* speech = iw3_media_decoder_create();
		const iw3_media_audio_format fmt = {
			.sample_rate = 48000,
			.channels = 2,
			.channel_mask = 3,
			.format = IW3_MEDIA_SAMPLE_FLOAT32,
		};
		iw3_media_audio_block block;
		iw3_media_audio_block_init(&block);
		const bool init = speech != NULL && iw3_media_decoder_open(speech, tone, NULL, 0) &&
		                  iw3_media_decoder_decode_audio(speech, &fmt);
		const bool read1 = init && iw3_media_decoder_read_audio(speech, &block) == IW3_MEDIA_READ_SAMPLE;
		bool nonzero = false;
		if (read1)
		{
			for (size_t i = 0; i < block.samples.count; ++i)
			{
				if (block.samples.p[i] != 0)
				{
					nonzero = true;
					break;
				}
			}
		}
		iw3_check(t, init && read1 && nonzero,
		          "bundled decode converts compressed audio to nonzero interleaved output PCM");
		const bool sought = init && iw3_media_decoder_seek(speech, IW3_TICKS_PER_SECOND / 2);
		const bool read2 = sought && iw3_media_decoder_read_audio(speech, &block) == IW3_MEDIA_READ_SAMPLE;
		iw3_check(t, read2 && block.time >= IW3_TICKS_PER_SECOND / 2 && block.time < 3 * IW3_TICKS_PER_SECOND / 4,
		          "seeking compressed audio drops the old resampler state and resumes at the requested time");
		iw3_media_audio_block_free(&block);
		iw3_media_decoder_destroy(speech);
		iw3_test_without_system_media_end();
	}

	test_media_playback(t, frames, tone, broken);

	av_remove_tree(root);
}

/* ---- Retro fixture builders (RetroTests.h) ------------------------------------------------------------------- */

static void build_c64_program(iw3_array* out, const char* text)
{
	const size_t tlen = strlen(text);
	const uint16_t next = (uint16_t)(0x0801 + 9 + tlen);
	const uint8_t hdr[9] = {
		0x01, 0x08, (uint8_t)next, (uint8_t)(next >> 8), 10, 0, 0x99, ' ', '"',
	};
	iw3_array_clear(out);
	(void)iw3_array_append(out, dd_view_of(hdr, sizeof hdr));
	(void)iw3_array_append(out, dd_view_of((const uint8_t*)text, tlen));
	const uint8_t tail[4] = {'"', 0, 0, 0};
	(void)iw3_array_append(out, dd_view_of(tail, sizeof tail));
}

static void build_sid_tune(iw3_array* out)
{
	iw3_array_clear(out);
	uint8_t hdr[0x7C];
	memset(hdr, 0, sizeof hdr);
	memcpy(hdr + 0x00, "PSID", 4);
	hdr[0x05] = 2;
	hdr[0x07] = 0x7C;
	hdr[0x0A] = 0x10;
	hdr[0x0C] = 0x10;
	hdr[0x0D] = 0x20;
	hdr[0x0F] = 3;
	hdr[0x11] = 2;
	memcpy(hdr + 0x16, "ImageWalker Test Tune", 21);
	memcpy(hdr + 0x36, "Test Author", 11);
	memcpy(hdr + 0x56, "1987 Test Publisher", 19);
	hdr[0x77] = 0x14;
	(void)iw3_array_append(out, dd_view_of(hdr, sizeof hdr));

	static const uint8_t code[] = {
		0x00, 0x10, 0xA9, 0x0F, 0x8D, 0x18, 0xD4, 0xA9, 0x45, 0x8D, 0x00, 0xD4, 0xA9, 0x1D, 0x8D, 0x01,
		0xD4, 0xA9, 0x09, 0x8D, 0x05, 0xD4, 0xA9, 0xF0, 0x8D, 0x06, 0xD4, 0xA9, 0x21, 0x8D, 0x04, 0xD4,
		0x60, 0xEA, 0xE6, 0xFB, 0xA5, 0xFB, 0xC9, 0x19, 0xD0, 0x05, 0xA9, 0x20, 0x8D, 0x04, 0xD4, 0x60,
	};
	(void)iw3_array_append(out, dd_view_of(code, sizeof code));
}

static void build_tracker_module(iw3_array* out)
{
	iw3_array_clear(out);
	const size_t total = 1084 + 1024 + 64;
	(void)iw3_array_reserve(out, total);
	uint8_t zero = 0;
	for (size_t i = 0; i < total; ++i)
	{
		(void)iw3_array_append(out, dd_view_of(&zero, 1));
	}
	memcpy(out->p, "ImageWalker tracker", 19);
	memcpy(out->p + 20, "Triangle", 8);
	out->p[43] = 32;
	out->p[45] = 64;
	out->p[49] = 32;
	out->p[950] = 1;
	out->p[951] = 0x7F;
	memcpy(out->p + 1080, "M.K.", 4);

	static const uint32_t rows[2] = {0, 32};
	static const uint32_t periods[2] = {428, 339};
	for (size_t r = 0; r < 2; ++r)
	{
		const size_t at = 1084u + rows[r] * 16u;
		out->p[at] = (uint8_t)(periods[r] >> 8);
		out->p[at + 1] = (uint8_t)periods[r];
		out->p[at + 2] = 0x10;
	}
	out->p[1084 + 6] = 0x0F;
	out->p[1084 + 7] = 1;
	for (int i = 0; i < 64; ++i)
	{
		const int level = (i < 32) ? (-96 + i * 6) : (96 - (i - 32) * 6);
		out->p[1084u + 1024u + (size_t)i] = (uint8_t)(int8_t)level;
	}
}

static bool retro_player_opened(void* ctx)
{
	(void)ctx;
	const iw3_av_player* p = iw3_app_player();
	if (p == NULL)
	{
		return false;
	}
	const iw3_playback_state st = iw3_av_player_status(p)->state;
	return st != IW3_PLAYBACK_OPENING && st != IW3_PLAYBACK_CLOSED;
}

static bool retro_player_error(void* ctx)
{
	(void)ctx;
	const iw3_av_player* p = iw3_app_player();
	return p != NULL && iw3_av_player_status(p)->state == IW3_PLAYBACK_ERROR;
}

static bool retro_sid_song_is_3(void* ctx)
{
	const dd_string* tune = (const dd_string*)ctx;
	const iw3_av_sid_render* r = iw3_retro_playing_sid(*tune);
	if (r == NULL)
	{
		return false;
	}
	c64_sid_render* h = iw3_av_sid_render_handle(r);
	const bool ok = retro_player_opened(NULL) && h != NULL && c64_sid_render_details(h).song == 3;
	iw3_av_sid_render_release(r);
	return ok;
}

static bool retro_c64_rows_ready(void* ctx)
{
	(void)ctx;
	return iw3_view_items_retro_rows() == 1;
}

static bool retro_c64_running_with_pictures(void* ctx)
{
	(void)ctx;
	return iw3_view_items_machine_running() && iw3_view_items_retro_pictures() > 0;
}

static bool retro_doc_text_ready(void* ctx)
{
	(void)ctx;
	return iw3_view_items_retro_is_text();
}

static bool retro_doc_hex_ready(void* ctx)
{
	(void)ctx;
	return iw3_view_items_retro_is_hex();
}

static bool retro_snapshot_shows(iw3_main_window_access* host, dd_test* t, const char* needle)
{
	if (host == NULL || host->ui_fx == NULL || needle == NULL)
	{
		return false;
	}
	(void)iw3_ui_test_frame(&host->ui_fx->window);
	const ui_snapshot* snap = iw3_ui_test_snapshot(&host->ui_fx->window);
	if (snap == NULL)
	{
		return false;
	}
	bool found = false;
	size_t n_nodes = 0;
	const ui_snapshot_node* nodes = (const ui_snapshot_node*)dd_block_array(&snap->block, snap->nodes,
	                                                                        sizeof(ui_snapshot_node),
	                                                                        _Alignof(ui_snapshot_node), &n_nodes);
	const dd_string pat = iw3_cs(needle);
	for (size_t i = 0; i < n_nodes && !found; ++i)
	{
		const dd_string nm = dd_block_string(&snap->block, nodes[i].name);
		const dd_string tx = dd_block_string(&snap->block, nodes[i].text);
		const dd_string ht = dd_block_string(&snap->block, nodes[i].hint);
		if (txt_contains(nm, pat) || txt_contains(tx, pat) || txt_contains(ht, pat))
		{
			found = true;
		}
	}
	dd_block_free(&snap->block, t->alloc);
	return found;
}

static void retro_set_items(iw3_view_state* vs, const iw3_folder_item* items, size_t count)
{
	iw3_view_items_clear_selection(vs);
	iw3_listing_clear(&vs->listing);
	for (size_t i = 0; i < count; ++i)
	{
		iw3_item item;
		iw3_item_init_from_scan(&item, &items[i]);
		if (iw3_listing_add(&vs->listing, &item) != NULL)
		{
			uint32_t* ord = (uint32_t*)iw3_array_push(&vs->listing.order);
			if (ord != NULL)
			{
				*ord = (uint32_t)i;
			}
		}
	}
	if (iw3_frame_view_ops(IW3_VIEW_TYPE_ITEMS) != NULL &&
	    iw3_frame_view_ops(IW3_VIEW_TYPE_ITEMS)->items_changed != NULL)
	{
		iw3_frame_view_ops(IW3_VIEW_TYPE_ITEMS)->items_changed(vs, true);
	}
}

static void check_retro_monitor_paint(dd_test* t, draw_text_cache* text, dd_string tune, dd_string song)
{
	iw3_display_state display = {0};
	display.sid = iw3_own_sid_render(tune, 0, 1.0);
	display.sid_mix.solo = -1;
	display.tracker = iw3_tracker_tune_render_create(song, NULL);
	iw3_tracker_channel_mix_init(&display.tracker_mix);
	float audio[512];
	const bool tracker_ready = display.tracker != NULL && iw3_tracker_tune_render_load(display.tracker) &&
	                           iw3_tracker_tune_render_read(display.tracker, 0, (dd_slice_f32){audio, 512}) != 0;
	iw3_check(t, display.sid != NULL && tracker_ready, "the retro monitors have data without an audio device");

	dd_arena frame;
	dd_arena_init_growable(&frame, t->alloc, 4096);
	iw3_sid_monitor_state* sid = dd_arena_alloc(&frame, sizeof *sid, _Alignof(iw3_sid_monitor_state));
	iw3_tracker_monitor_state* tracker = dd_arena_alloc(&frame, sizeof *tracker, _Alignof(iw3_tracker_monitor_state));
	iw3_check(t, sid != NULL && tracker != NULL, "the retro monitors have room for their state");
	const dd_arena_mark start = dd_arena_save(&frame);
	draw_list list;
	draw_recorder rec = draw_list_begin(&list, &frame);
	const ui_paint_event paint = {.rec = &rec,
	                              .pixels = {0, 0, 1120, 700},
	                              .scale = 1.0f,
	                              .text = text,
	                              .scratch = &frame};
	if (display.sid != NULL && sid != NULL)
	{
		iw3_sid_monitor_init(sid, &display, false, false);
		iw3_sid_monitor_paint(sid, NULL, &paint);
		const dd_status result = draw_list_end(&rec);
		const draw_cmd_view commands = draw_list_commands(&list);
		bool voice_text = false;
		for (size_t i = 0; i < commands.len; ++i)
		{
			const draw_cmd* cmd = &commands.p[i];
			if (cmd->op == DRAW_OP_TEXT && ld_rect_contains(sid->drawn.voices[0], cmd->p.text.origin))
			{
				const draw_text_layout* layout = draw_list_layout(&list, cmd);
				voice_text = voice_text || (layout != NULL && layout->glyphs.len != 0);
			}
		}
		iw3_check(t, result == DD_OK && commands.len > 256 && voice_text,
		          "SID waveforms and voice labels survive drawing in the same arena");
		dd_arena_restore(&frame, start);
	}
	if (tracker_ready && tracker != NULL)
	{
		rec = draw_list_begin(&list, &frame);
		iw3_tracker_monitor_init(tracker, &display, false);
		iw3_tracker_monitor_paint(tracker, NULL, &paint);
		const dd_status result = draw_list_end(&rec);
		const draw_cmd_view commands = draw_list_commands(&list);
		bool highlighted = false;
		for (size_t i = 0; i < commands.len; ++i)
		{
			if (commands.p[i].op == DRAW_OP_TEXT && draw_list_highlights(&list, &commands.p[i]).len > 0)
			{
				highlighted = true;
				break;
			}
		}
		iw3_check(t, result == DD_OK && highlighted, "tracker rows retain their text and field highlights");
		iw3_tracker_monitor_destroy(tracker);
	}
	dd_arena_free(&frame);
	iw3_av_sid_render_release(display.sid);
	iw3_tracker_tune_render_release(display.tracker);
	iw3_tracker_channel_mix_free(&display.tracker_mix);
}

void iw3_test_retro_previews(dd_test* t)
{
	iw3_section(t, "Commodore 64, SID, tracker and other files");

	iw3_check(t,
	          iw3_classify(iw3_cs("tune.sid"), false) == IW3_ITEM_AUDIO &&
	              iw3_classify(iw3_cs("song.mod"), false) == IW3_ITEM_AUDIO &&
	              iw3_classify(iw3_cs("song.XM"), false) == IW3_ITEM_AUDIO &&
	              iw3_classify(iw3_cs("song.s3m"), false) == IW3_ITEM_AUDIO &&
	              iw3_classify(iw3_cs("song.it"), false) == IW3_ITEM_AUDIO,
	          "SID tunes and tracker modules are listed with the sounds, as Diffractor groups them");

	iw3_check(t,
	          iw3_classify(iw3_cs("game.d64"), false) == IW3_ITEM_OTHER &&
	              iw3_classify(iw3_cs("game.crt"), false) == IW3_ITEM_OTHER &&
	              iw3_retro_preview_of(iw3_cs("game.d64"), IW3_ITEM_OTHER) == IW3_PREVIEW_COMMODORE &&
	              iw3_retro_preview_of(iw3_cs("game.prg"), IW3_ITEM_OTHER) == IW3_PREVIEW_COMMODORE &&
	              iw3_retro_preview_of(iw3_cs("notes.txt"), IW3_ITEM_DOCUMENT) == IW3_PREVIEW_DOCUMENT &&
	              iw3_retro_preview_of(iw3_cs("song.mp3"), IW3_ITEM_AUDIO) == IW3_PREVIEW_NONE,
	          "a Commodore 64's media is listed, and any other file shown as a document");

	uint8_t root_buf[512];
	const dd_string root = iw3_test_fixture_folder("iw30-retro", dd_slice_of(root_buf, sizeof root_buf));
	if (root.len == 0 || sys_dir_create(root, NULL) != DD_OK)
	{
		iw3_check(t, false, "the retro fixtures have a writable folder");
		return;
	}

	char tune_buf[512];
	char song_buf[512];
	char game_buf[512];
	char notes_buf[512];
	char blob_buf[512];
	(void)snprintf(tune_buf, sizeof tune_buf, "%.*s/tune.sid", (int)root.len, (const char*)root.p);
	(void)snprintf(song_buf, sizeof song_buf, "%.*s/song.mod", (int)root.len, (const char*)root.p);
	(void)snprintf(game_buf, sizeof game_buf, "%.*s/game.prg", (int)root.len, (const char*)root.p);
	(void)snprintf(notes_buf, sizeof notes_buf, "%.*s/notes.txt", (int)root.len, (const char*)root.p);
	(void)snprintf(blob_buf, sizeof blob_buf, "%.*s/blob.bin", (int)root.len, (const char*)root.p);

	const dd_string tune = iw3_cs(tune_buf);
	const dd_string song = iw3_cs(song_buf);
	const dd_string game = iw3_cs(game_buf);
	const dd_string notes = iw3_cs(notes_buf);
	const dd_string blob = iw3_cs(blob_buf);

	iw3_array sid_b;
	iw3_array mod_b;
	iw3_array prg_b;
	iw3_array_init(&sid_b, sizeof(uint8_t));
	iw3_array_init(&mod_b, sizeof(uint8_t));
	iw3_array_init(&prg_b, sizeof(uint8_t));
	build_sid_tune(&sid_b);
	build_tracker_module(&mod_b);
	build_c64_program(&prg_b, "HELLO");

	const char* notes_txt = "Hello notes\n";
	uint8_t blob_bytes[256];
	for (size_t i = 0; i < 256; ++i)
	{
		blob_bytes[i] = (uint8_t)i;
	}

	const bool written = iw3_test_write_bytes(tune, iw3_array_bytes(&sid_b)) &&
	                     iw3_test_write_bytes(song, iw3_array_bytes(&mod_b)) &&
	                     iw3_test_write_bytes(game, iw3_array_bytes(&prg_b)) &&
	                     iw3_test_write_bytes(notes, dd_view_of((const uint8_t*)notes_txt, strlen(notes_txt))) &&
	                     iw3_test_write_bytes(blob, dd_view_of(blob_bytes, sizeof blob_bytes));
	iw3_array_free(&sid_b);
	iw3_array_free(&mod_b);
	iw3_array_free(&prg_b);

	iw3_check(t, written, "the retro fixtures are written");
	if (!written)
	{
		av_remove_tree(root);
		return;
	}

	iw3_media_info unshown;
	iw3_media_probe(tune, NULL, 0, &unshown);
	iw3_check(t,
	          unshown.has_audio && !unshown.has_video &&
	              unshown.duration == (int64_t)C64_SID_TUNE_SECONDS * (int64_t)IW3_TICKS_PER_SECOND,
	          "a SID tune not shown plays as sound for the span every tune is given");
	iw3_media_info_free(&unshown);

	const iw3_item_metadata details = iw3_read_metadata(tune);
	iw3_check(t,
	          dd_string_eq(details.title, iw3_cs("ImageWalker Test Tune")) &&
	              dd_string_eq(details.artist, iw3_cs("Test Author")) && details.year == 1987 &&
	              dd_string_eq(details.codec, iw3_cs("MOS 6581")),
	          "a SID tune's details are its header's: its title, author, year and chip");

	iw3_media_info mod_info;
	iw3_media_probe(song, NULL, 0, &mod_info);
	const iw3_item_metadata mod_details = iw3_read_metadata(song);
	iw3_check(t,
	          mod_info.has_audio && mod_info.has_duration && mod_info.duration > 0 &&
	              dd_string_eq(mod_details.title, iw3_cs("ImageWalker tracker")) && mod_details.codec.len != 0,
	          "a tracker module plays as sound, with its title and its format");
	iw3_media_info_free(&mod_info);

	/* Headless window & retro canvas checks */
	iw3_main_window_access host;
	const bool win_ok = iw3_main_window_access_init(&host, t, NULL, IW3_TEST_FRAME_HEADLESS);
	iw3_check(t, win_ok, "the retro preview window is available");
	if (!win_ok)
	{
		iw3_retro_forget_tune();
		av_remove_tree(root);
		return;
	}
	(void)iw3_ui_test_show(host.ui_fx, NULL);
	check_retro_monitor_paint(t, host.ui_fx->host.text, tune, song);
	(void)ui_window_set_view(host.ui_fx->window.w, 0, iw3_view_items_ops.view(), iw3_view_items_ops.fn, NULL);
	iw3_view_items_ops.activate(iw3_view_state_instance(), (ld_size){1000, 700});
	(void)iw3_ui_test_frame(&host.ui_fx->window);

	iw3_view_state* vs = iw3_view_state_instance();
	iw3_folder_item items[5];
	memset(items, 0, sizeof items);
	items[0].path = iw3_intern(tune);
	items[0].kind = IW3_ITEM_AUDIO;
	items[1].path = iw3_intern(song);
	items[1].kind = IW3_ITEM_AUDIO;
	items[2].path = iw3_intern(game);
	items[2].kind = IW3_ITEM_OTHER;
	items[3].path = iw3_intern(notes);
	items[3].kind = IW3_ITEM_DOCUMENT;
	items[4].path = iw3_intern(blob);
	items[4].kind = IW3_ITEM_OTHER;
	retro_set_items(vs, items, 5);

	pf_audio_device devs[16];
	size_t dev_count = 0;
	const bool no_audio = pf_audio_devices((pf_audio_device_slice){devs, 16}, &dev_count) != DD_OK || dev_count == 0;
	if (no_audio)
	{
		iw3_view_items_select_index(0, false, false);
		const bool err_ok = iw3_test_wait_until(retro_player_error, NULL, 60000);
		const iw3_av_player* p = iw3_app_player();
		iw3_check(t,
		          err_ok && p != NULL && txt_contains(iw3_cs(iw3_av_player_status(p)->error), iw3_cs("audio output")),
		          "a SID tune with no audio output fails visibly");
		iw3_skip(t, "Playing a SID tune or a tracker module needs an audio endpoint.");
	}
	else
	{
		iw3_view_items_select_index(0, false, false);
		const bool sid_ok = iw3_test_wait_until(retro_player_opened, NULL, 60000);
		const iw3_av_player* p = iw3_app_player();
		iw3_check(t, sid_ok && p != NULL && iw3_av_player_status(p)->state != IW3_PLAYBACK_ERROR,
		          "selecting a SID tune opens it in the player");
		if (sid_ok && p != NULL)
		{
			const iw3_playback_status* heard = iw3_av_player_status(p);
			iw3_check(t, heard->has_duration && heard->duration <= 2 * (int64_t)IW3_TICKS_PER_SECOND,
			          "the tune shown plays for as long as a scan finds it lasts, not three minutes");
			iw3_check(t, iw3_main_window_access_editable_item(&host).len == 0,
			          "a SID tune is played, never opened for editing");
			iw3_check(t,
			          retro_snapshot_shows(&host, t, "ImageWalker Test Tune") &&
			              retro_snapshot_shows(&host, t, "MOS 6581") && retro_snapshot_shows(&host, t, "Tune 2 of 3"),
			          "its panel shows the tune's title, its chip and which of its tunes plays");

			iw3_view_items_choose_sid_song(3);
			iw3_check(t, iw3_test_wait_until(retro_sid_song_is_3, (void*)(uintptr_t)&tune, 60000),
			          "choosing another of its tunes plays that one");

			iw3_view_items_select_index(1, false, false);
			const bool mod_ok = iw3_test_wait_until(retro_player_opened, NULL, 10000);
			p = iw3_app_player();
			iw3_check(t, mod_ok && p != NULL && iw3_av_player_status(p)->state != IW3_PLAYBACK_ERROR,
			          "selecting a tracker module opens it in the player");
			iw3_check(t, retro_snapshot_shows(&host, t, "ImageWalker tracker"), "its panel shows the module's title");
		}
	}

	const iw3_async_mode previous_mode = iw3_async_mode_now();
	iw3_async_set_mode(IW3_ASYNC_DEFERRED);
	iw3_view_items_select_index(2, false, false);
	iw3_check(t, iw3_test_wait_until(retro_c64_rows_ready, NULL, 5000) && iw3_app_player() == NULL,
	          "a program file is listed as the C64 lists it, in place of a player");
	iw3_check(t, retro_snapshot_shows(&host, t, "Start"), "and the one thing it holds has Start under it");
	iw3_check(t, !retro_snapshot_shows(&host, t, "Hex"), "a program does not also show a hex viewer");
	bool whole = false;
	const ld_size fit = iw3_fit_c64_picture((ld_size){800, 600}, &whole);
	iw3_check(t, !whole && fit.width == 800 && fit.height == 567, "the emulator fills the width without stretching");
	iw3_check(t, !retro_snapshot_shows(&host, t, "Fit"), "with no zoom shown over a listing, which does not zoom");

	iw3_view_items_start_c64(0);
	iw3_check(t, iw3_test_wait_until(retro_c64_running_with_pictures, NULL, 30000),
	          "Start runs it on a Commodore 64, whose pictures show as it makes them");
	iw3_check(t, iw3_view_items_holding_screen(), "the screen stays on while the machine runs");
	const bool space_taken = ui_window_input(host.ui_fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN,
	                                                                           .via = UI_VIA_KEY,
	                                                                           .key = UI_KEY_SPACE});
	iw3_check(t, space_taken && iw3_app_player() == NULL, "Space is the machine's fire button, not the player's");

	{
		const int32_t focus = iw3_view_items_focused_index();
		const bool muted = iw3_view_items_muted();
		const bool auto_play = iw3_view_items_playback()->auto_play;
		static const uint16_t keys[] =
			{'E',       'K',           '1',           UI_KEY_BACKSPACE, UI_KEY_LEFT,    UI_KEY_RIGHT,
		     UI_KEY_UP, UI_KEY_DOWN,   UI_KEY_HOME,   UI_KEY_END,       UI_KEY_PAGE_UP, UI_KEY_PAGE_DOWN,
		     UI_KEY_F1, UI_KEY_F1 + 6, UI_KEY_F1 + 8, UI_KEY_PAUSE};
		bool taken = true;
		for (size_t i = 0; i < sizeof keys / sizeof keys[0]; ++i)
		{
			taken = ui_window_input(host.ui_fx->window.w,
			                        &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = keys[i]}) &&
			        taken;
		}
		taken = ui_window_input(host.ui_fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN,
		                                                          .via = UI_VIA_KEY,
		                                                          .key = 'K',
		                                                          .mods = UI_MOD_SHIFT}) &&
		        taken;
		taken = ui_window_input(host.ui_fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN,
		                                                          .via = UI_VIA_KEY,
		                                                          .key = UI_KEY_F1 + 6,
		                                                          .mods = UI_MOD_CTRL}) &&
		        taken;
		iw3_check(t,
		          taken && iw3_view_items_machine_running() && iw3_view_items_focused_index() == focus &&
		              iw3_view_items_muted() == muted && iw3_view_items_playback()->auto_play == auto_play &&
		              !iw3_frame_is_full_screen() && !iw3_frame_task_active(),
		          "letters, digits, the arrows, the function keys, Page Up and Page Down are the machine's");
		iw3_check(t,
		          iw3_view_items_machine_key(UI_KEY_ENTER, 0) && !iw3_view_items_machine_key(UI_KEY_F1 + 11, 0) &&
		              !iw3_view_items_machine_key('K', UI_MOD_ALT) && !iw3_view_items_machine_key(UI_KEY_ESCAPE, 0),
		          "Return too, but not a key it lacks, an Alt shortcut or Escape");
	}

	(void)ui_window_input(host.ui_fx->window.w,
	                      &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_ESCAPE});
	iw3_check(t,
	          !iw3_view_items_machine_running() && iw3_view_items_retro_rows() == 1 && !iw3_view_items_holding_screen(),
	          "Escape switches the machine off and shows the listing again");

	iw3_view_items_select_index(3, false, false);
	iw3_check(t, iw3_test_wait_until(retro_doc_text_ready, NULL, 5000), "a text file is shown as its text");
	iw3_check(t, retro_snapshot_shows(&host, t, "Hello") && retro_snapshot_shows(&host, t, "notes"),
	          "read-only, in the canvas");

	iw3_view_items_select_index(4, false, false);
	iw3_check(t, iw3_test_wait_until(retro_doc_hex_ready, NULL, 5000),
	          "a file that is not text is shown as a hex dump");
	(void)iw3_ui_test_frame(&host.ui_fx->window);
	iw3_check(t, retro_snapshot_shows(&host, t, "0000") && retro_snapshot_shows(&host, t, "00 01 02 03"),
	          "its offsets and bytes in hexadecimal");

	iw3_main_window_access_fini(&host);
	iw3_async_set_mode(previous_mode);
	iw3_retro_forget_tune();
	av_remove_tree(root);
}
