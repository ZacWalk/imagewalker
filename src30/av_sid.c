// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: SID tunes as audio the player plays like any other file: lib64's render read as PCM through the WAV
// stream, described as the index describes the file, and coordinated with the shown-tune state.
// The SID renderer and WAV bridge carry forward Retro.cpp.

#include "av_sid.h"
#include "av_format.h"
#include "files.h"

#include "lib64/roms.h"
#include "lib64/sid.h"
#include "libdesktop/sys/atomic.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/sync.h"
#include "libdesktop/sys/thread.h"
#include "libdesktop/sys/time.h"

#include <string.h>

enum
{
	IW3_RETRO_TRACKED_RENDERS = 4
};

struct iw3_av_sid_render
{
	iw3_shared shared;
	c64_sid_render* render;
	sys_mutex render_mutex;
	sys_mutex data_mutex;
	sys_mutex desc_mutex;
	bool has_description;
	iw3_av_media_info description;
};

static void sid_lock_cb(void* ctx, bool exclusive)
{
	sys_mutex* m = (sys_mutex*)ctx;
	if (exclusive)
	{
		sys_mutex_lock_exclusive(m);
	}
	else
	{
		sys_mutex_lock_shared(m);
	}
}

static void sid_unlock_cb(void* ctx, bool exclusive)
{
	sys_mutex* m = (sys_mutex*)ctx;
	if (exclusive)
	{
		sys_mutex_unlock_exclusive(m);
	}
	else
	{
		sys_mutex_unlock_shared(m);
	}
}

static void sid_render_shared_release(iw3_shared* s)
{
	iw3_av_sid_render* self = (iw3_av_sid_render*)(void*)s;
	if (self->render != NULL)
	{
		c64_sid_render_destroy(self->render, self->shared.alloc);
		self->render = NULL;
	}
	if (self->has_description)
	{
		iw3_av_media_info_free(&self->description);
		self->has_description = false;
	}
}

iw3_av_sid_render* iw3_own_sid_render(dd_string path, int32_t song, double seconds)
{
	if (path.p == NULL || path.len == 0)
	{
		return NULL;
	}

	iw3_av_sid_render* self = (iw3_av_sid_render*)(void*)iw3_shared_alloc(sizeof(*self), IW3_SHARED_SID_RENDER,
	                                                                      sid_render_shared_release);
	if (self == NULL)
	{
		return NULL;
	}

	c64_sid_render_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.roms = c64_roms_builtin();
	cfg.path = path;
	cfg.song = song > 0 ? (uint32_t)song : 0u;
	cfg.seconds = seconds;
	cfg.alloc = self->shared.alloc;
	cfg.rendering.lock = sid_lock_cb;
	cfg.rendering.unlock = sid_unlock_cb;
	cfg.rendering.ctx = &self->render_mutex;
	cfg.data.lock = sid_lock_cb;
	cfg.data.unlock = sid_unlock_cb;
	cfg.data.ctx = &self->data_mutex;

	const dd_status st = c64_sid_render_create(&cfg, self->shared.alloc, &self->render);
	if (st != DD_OK || self->render == NULL)
	{
		iw3_shared_release(&self->shared);
		return NULL;
	}

	return self;
}

const iw3_av_sid_render* iw3_av_sid_render_retain(const iw3_av_sid_render* render)
{
	if (render == NULL)
	{
		return NULL;
	}
	return (const iw3_av_sid_render*)(const void*)iw3_shared_retain(&render->shared);
}

void iw3_av_sid_render_release(const iw3_av_sid_render* render)
{
	if (render != NULL)
	{
		iw3_shared_release(&render->shared);
	}
}

c64_sid_render* iw3_av_sid_render_handle(const iw3_av_sid_render* render)
{
	return render != NULL ? render->render : NULL;
}

typedef struct sid_cancel_ctx
{
	const iw3_cancel* cancel;
	uint32_t generation;
	uint32_t shown_generation;
	uint64_t deadline_ns;
	bool check_shown;
	bool timed_out;
} sid_cancel_ctx;

static uint32_t g_shown_generation = 0;

static bool sid_progress_cb(void* ctx, uint64_t done, uint64_t total)
{
	(void)done;
	(void)total;
	sid_cancel_ctx* c = (sid_cancel_ctx*)ctx;
	if (c->cancel != NULL && iw3_cancelled(c->cancel, c->generation))
	{
		return false;
	}
	if (c->check_shown && sys_atomic_load_u32(&g_shown_generation) != c->shown_generation)
	{
		return false;
	}
	if (c->deadline_ns != 0 && sys_monotonic_ns() >= c->deadline_ns)
	{
		c->timed_out = true;
		return false;
	}
	return true;
}

bool iw3_finish_sid_length(iw3_av_sid_render* render, const iw3_cancel* cancel, uint32_t generation)
{
	if (render == NULL || render->render == NULL)
	{
		return false;
	}

	const dd_string path = c64_sid_render_path(render->render);
	const uint32_t song = c64_sid_render_requested_song(render->render);

	sys_file file;
	memset(&file, 0, sizeof(file));
	sys_open_mode mode;
	memset(&mode, 0, sizeof(mode));
	mode.access = SYS_ACCESS_READ;
	mode.disposition = SYS_OPEN_EXISTING;
	mode.share = SYS_SHARE_ALL;
	mode.sequential = true;

	if (sys_file_open(path, mode, &file, NULL) != DD_OK)
	{
		return false;
	}

	const dd_file_reader reader = sys_file_reader(&file);
	const c64_roms roms = c64_roms_builtin();

	sid_cancel_ctx cctx;
	memset(&cctx, 0, sizeof(cctx));
	cctx.cancel = cancel;
	cctx.generation = generation;

	dd_progress progress;
	memset(&progress, 0, sizeof(progress));
	progress.report = sid_progress_cb;
	progress.ctx = &cctx;

	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 256u * 1024u);
	c64_sid_length length;
	memset(&length, 0, sizeof(length));

	const dd_status st = c64_sid_find_length(NULL, &reader, song, &roms, &progress, &scratch, &length);
	dd_arena_free(&scratch);
	sys_file_close(&file);

	if (st != DD_OK)
	{
		return false;
	}

	c64_sid_render_set_length(render->render, length);
	return length.how != C64_SID_END_UNKNOWN;
}

static bool sid_pcm_load(void* ctx)
{
	iw3_av_sid_render* self = (iw3_av_sid_render*)ctx;
	const dd_string path = c64_sid_render_path(self->render);

	sys_file file;
	memset(&file, 0, sizeof(file));
	sys_open_mode mode;
	memset(&mode, 0, sizeof(mode));
	mode.access = SYS_ACCESS_READ;
	mode.disposition = SYS_OPEN_EXISTING;
	mode.share = SYS_SHARE_ALL;
	mode.sequential = true;

	if (sys_file_open(path, mode, &file, NULL) != DD_OK)
	{
		return false;
	}

	const dd_file_reader reader = sys_file_reader(&file);
	const dd_status load_st = c64_sid_render_load(self->render, &reader);
	if (load_st != DD_OK)
	{
		sys_file_close(&file);
		return false;
	}

	uint8_t* head = (uint8_t*)self->shared.alloc->alloc(self->shared.alloc->ctx, C64_SID_FILE_MAX);
	if (head != NULL)
	{
		size_t got = 0;
		const dd_status read_st = sys_file_read_at(&file, 0, dd_slice_of(head, C64_SID_FILE_MAX), &got, NULL);
		if (read_st == DD_OK && got > 0)
		{
			iw3_av_media_info desc;
			iw3_av_media_info_init(&desc);
			iw3_files_scan_sid_to_info(dd_view_of(head, got), &desc);
			sys_mutex_lock_exclusive(&self->desc_mutex);
			if (self->has_description)
			{
				iw3_av_media_info_free(&self->description);
			}
			self->description = desc;
			self->has_description = true;
			sys_mutex_unlock_exclusive(&self->desc_mutex);
		}
		self->shared.alloc->free(self->shared.alloc->ctx, head, C64_SID_FILE_MAX);
	}

	sys_file_close(&file);
	return true;
}

static iw3_rendered_audio_format sid_pcm_format(const void* ctx)
{
	(void)ctx;
	iw3_rendered_audio_format fmt;
	fmt.sample_rate = C64_SID_SAMPLE_RATE;
	fmt.channels = 1;
	return fmt;
}

static uint64_t sid_pcm_sample_count(const void* ctx)
{
	const iw3_av_sid_render* self = (const iw3_av_sid_render*)ctx;
	return c64_sid_render_sample_count(self->render);
}

static size_t sid_pcm_read(void* ctx, uint64_t first, dd_slice_u8 out)
{
	iw3_av_sid_render* self = (iw3_av_sid_render*)ctx;
	size_t got = 0;
	const size_t count = out.len / sizeof(int16_t);
	const dd_status st = c64_sid_render_read(self->render, first, dd_slice_i16_make((int16_t*)(void*)out.p, count),
	                                         &got);
	if (st != DD_OK)
	{
		iw3_log(iw3_cs("iw3_sid_pcm_read"), dd_status_name(st));
	}
	return got;
}

static dd_string sid_pcm_path(const void* ctx)
{
	const iw3_av_sid_render* self = (const iw3_av_sid_render*)ctx;
	return c64_sid_render_path(self->render);
}

static void sid_pcm_describe(const void* ctx, iw3_av_media_info* info)
{
	iw3_av_sid_render* self = (iw3_av_sid_render*)(uintptr_t)ctx;

	sys_mutex_lock_shared(&self->desc_mutex);
	const bool have = self->has_description;
	if (have)
	{
		for (size_t i = 0; i < self->description.metadata.count; ++i)
		{
			const iw3_metadata_block* src = (const iw3_metadata_block*)iw3_array_at(&self->description.metadata, i);
			iw3_metadata_block* dst = (iw3_metadata_block*)iw3_array_push(&info->metadata);
			if (dst != NULL)
			{
				(void)iw3_metadata_block_copy(dst, src);
			}
		}
	}
	sys_mutex_unlock_shared(&self->desc_mutex);

	if (!have)
	{
		return;
	}

	c64_sid_details details;
	memset(&details, 0, sizeof(details));
	details = c64_sid_render_details(self->render);
	const dd_string chip = c64_sid_chip_name(details.chip_8580);
	info->audio_codec = iw3_intern(chip);
	info->bitrate = 0;

	for (size_t i = 0; i < info->streams.count; ++i)
	{
		iw3_av_stream_info* st = (iw3_av_stream_info*)iw3_array_at(&info->streams, i);
		if (st->type == IW3_AV_STREAM_AUDIO)
		{
			st->codec = info->audio_codec;
		}
	}
}

static void sid_pcm_release(void* ctx)
{
	iw3_av_sid_render_release((const iw3_av_sid_render*)ctx);
}

iw3_rendered_audio_stream* iw3_open_sid_audio_stream(iw3_av_sid_render* render)
{
	if (render == NULL)
	{
		return NULL;
	}

	iw3_pcm_render_ops ops;
	memset(&ops, 0, sizeof(ops));
	ops.load = sid_pcm_load;
	ops.format = sid_pcm_format;
	ops.sample_count = sid_pcm_sample_count;
	ops.read = sid_pcm_read;
	ops.path = sid_pcm_path;
	ops.describe = sid_pcm_describe;
	ops.release = sid_pcm_release;

	const iw3_av_sid_render* retained = iw3_av_sid_render_retain(render);
	iw3_rendered_audio_stream* stream = iw3_rendered_audio_stream_create(&ops, (void*)(uintptr_t)retained,
	                                                                     IW3_PCM_SAMPLE_I16);
	if (stream == NULL)
	{
		iw3_av_sid_render_release(retained);
	}
	return stream;
}

/* ---- Retro classification & shown-tune coordination ---------------------------------------------------------- */

typedef struct iw3_retro_shown
{
	dd_string path; /* interned */
	int32_t song;
	const iw3_av_sid_render* sid;
	bool scanning;
	iw3_tracker_tune_render* trackers[IW3_RETRO_TRACKED_RENDERS];
	size_t tracker_count;
} iw3_retro_shown;

static sys_mutex g_shown_mutex;
static iw3_retro_shown g_shown;

static void clear_shown_locked(void)
{
	iw3_av_sid_render_release(g_shown.sid);
	for (size_t i = 0; i < g_shown.tracker_count; ++i)
	{
		iw3_tracker_tune_render_release(g_shown.trackers[i]);
	}
	memset(&g_shown, 0, sizeof(g_shown));
}

bool iw3_retro_is_sid(dd_string path)
{
	return iw3_text_ieq(sys_path_extension(path), iw3_cs(".sid"));
}

bool iw3_retro_is_tracker(dd_string path)
{
	return iw3_is_tracker_extension(sys_path_extension(path));
}

bool iw3_retro_is_commodore(dd_string path)
{
	static const char* const exts[] = {".d64", ".d71", ".d81", ".t64", ".crt", ".prg", ".p00"};
	const dd_string ext = sys_path_extension(path);
	for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); ++i)
	{
		if (iw3_text_ieq(ext, iw3_cs(exts[i])))
		{
			return true;
		}
	}
	return false;
}

bool iw3_retro_is_rendered(dd_string path)
{
	return iw3_retro_is_sid(path) || iw3_retro_is_tracker(path);
}

iw3_retro_preview iw3_retro_preview_of(dd_string path, iw3_item_kind kind)
{
	switch (kind)
	{
	case IW3_ITEM_AUDIO:
		if (iw3_retro_is_sid(path))
		{
			return IW3_PREVIEW_SID;
		}
		if (iw3_retro_is_tracker(path))
		{
			return IW3_PREVIEW_TRACKER;
		}
		return IW3_PREVIEW_NONE;
	case IW3_ITEM_DOCUMENT:
	case IW3_ITEM_OTHER: return iw3_retro_is_commodore(path) ? IW3_PREVIEW_COMMODORE : IW3_PREVIEW_DOCUMENT;
	case IW3_ITEM_FOLDER:
	case IW3_ITEM_IMAGE:
	case IW3_ITEM_VIDEO: return IW3_PREVIEW_NONE;
	}
	return IW3_PREVIEW_NONE;
}

void iw3_retro_show_tune(dd_string path, int32_t song)
{
	const dd_string interned = iw3_intern(path);
	sys_mutex_lock_exclusive(&g_shown_mutex);
	if (iw3_text_ieq(g_shown.path, interned) && g_shown.song == song)
	{
		sys_mutex_unlock_exclusive(&g_shown_mutex);
		return;
	}
	sys_atomic_add_u32(&g_shown_generation, 1u);
	clear_shown_locked();
	g_shown.path = interned;
	g_shown.song = song;
	sys_mutex_unlock_exclusive(&g_shown_mutex);
}

void iw3_retro_forget_tune(void)
{
	sys_mutex_lock_exclusive(&g_shown_mutex);
	sys_atomic_add_u32(&g_shown_generation, 1u);
	clear_shown_locked();
	sys_mutex_unlock_exclusive(&g_shown_mutex);
}

int32_t iw3_retro_shown_song(dd_string path)
{
	sys_mutex_lock_shared(&g_shown_mutex);
	const int32_t song = iw3_text_ieq(g_shown.path, path) ? g_shown.song : 0;
	sys_mutex_unlock_shared(&g_shown_mutex);
	return song;
}

const iw3_av_sid_render* iw3_retro_playing_sid(dd_string path)
{
	sys_mutex_lock_shared(&g_shown_mutex);
	const iw3_av_sid_render* res = iw3_text_ieq(g_shown.path, path) ? iw3_av_sid_render_retain(g_shown.sid) : NULL;
	sys_mutex_unlock_shared(&g_shown_mutex);
	return res;
}

const iw3_av_sid_render* iw3_retro_current_sid(void)
{
	sys_mutex_lock_shared(&g_shown_mutex);
	const iw3_av_sid_render* res = iw3_av_sid_render_retain(g_shown.sid);
	sys_mutex_unlock_shared(&g_shown_mutex);
	return res;
}

iw3_tracker_tune_render* iw3_retro_playing_tracker(dd_string path)
{
	sys_mutex_lock_shared(&g_shown_mutex);
	if (!iw3_text_ieq(g_shown.path, path))
	{
		sys_mutex_unlock_shared(&g_shown_mutex);
		return NULL;
	}
	iw3_tracker_tune_render* best = NULL;
	uint64_t best_rev = 0;
	for (size_t i = 0; i < g_shown.tracker_count; ++i)
	{
		iw3_tracker_tune_render* r = g_shown.trackers[i];
		if (r != NULL)
		{
			const uint64_t rev = iw3_tracker_tune_render_revision(r);
			if (best == NULL || rev > best_rev)
			{
				best = r;
				best_rev = rev;
			}
		}
	}
	iw3_tracker_tune_render* res = iw3_tracker_tune_render_retain(best);
	sys_mutex_unlock_shared(&g_shown_mutex);
	return res;
}

const iw3_tracker_tune_render* iw3_retro_current_tracker(void)
{
	sys_mutex_lock_shared(&g_shown_mutex);
	iw3_tracker_tune_render* best = NULL;
	uint64_t best_rev = 0;
	for (size_t i = 0; i < g_shown.tracker_count; ++i)
	{
		iw3_tracker_tune_render* r = g_shown.trackers[i];
		if (r != NULL)
		{
			const uint64_t rev = iw3_tracker_tune_render_revision(r);
			if (best == NULL || rev > best_rev)
			{
				best = r;
				best_rev = rev;
			}
		}
	}
	const iw3_tracker_tune_render* res = iw3_tracker_tune_render_retain(best);
	sys_mutex_unlock_shared(&g_shown_mutex);
	return res;
}

static iw3_rendered_audio_stream* shown_sid_stream(dd_string path, const iw3_cancel* cancel, uint32_t generation)
{
	sys_mutex_lock_exclusive(&g_shown_mutex);
	const uint32_t shown_gen = sys_atomic_load_u32(&g_shown_generation);

	while (sys_atomic_load_u32(&g_shown_generation) == shown_gen && iw3_text_ieq(g_shown.path, path) &&
	       g_shown.sid == NULL && g_shown.scanning && (cancel == NULL || !iw3_cancelled(cancel, generation)))
	{
		sys_mutex_unlock_exclusive(&g_shown_mutex);
		sys_sleep_ms(20);
		sys_mutex_lock_exclusive(&g_shown_mutex);
	}

	if (cancel != NULL && iw3_cancelled(cancel, generation))
	{
		sys_mutex_unlock_exclusive(&g_shown_mutex);
		return NULL;
	}

	const bool is_cur = sys_atomic_load_u32(&g_shown_generation) == shown_gen && iw3_text_ieq(g_shown.path, path);
	if (is_cur && g_shown.sid != NULL)
	{
		const iw3_av_sid_render* retained = iw3_av_sid_render_retain(g_shown.sid);
		sys_mutex_unlock_exclusive(&g_shown_mutex);
		iw3_rendered_audio_stream* s = iw3_open_sid_audio_stream((iw3_av_sid_render*)(uintptr_t)retained);
		iw3_av_sid_render_release(retained);
		return s;
	}

	if (!is_cur)
	{
		sys_mutex_unlock_exclusive(&g_shown_mutex);
		iw3_av_sid_render* fallback = iw3_own_sid_render(path, 0, (double)C64_SID_TUNE_SECONDS);
		iw3_rendered_audio_stream* s = iw3_open_sid_audio_stream(fallback);
		iw3_av_sid_render_release(fallback);
		return s;
	}

	g_shown.scanning = true;
	const int32_t song = g_shown.song;
	sys_mutex_unlock_exclusive(&g_shown_mutex);

	iw3_av_sid_render* render = NULL;
	sys_file file;
	memset(&file, 0, sizeof(file));
	sys_open_mode mode;
	memset(&mode, 0, sizeof(mode));
	mode.access = SYS_ACCESS_READ;
	mode.disposition = SYS_OPEN_EXISTING;
	mode.share = SYS_SHARE_ALL;
	mode.sequential = true;

	if (sys_file_open(path, mode, &file, NULL) == DD_OK)
	{
		const dd_file_reader reader = sys_file_reader(&file);
		const c64_roms roms = c64_roms_builtin();

		sid_cancel_ctx cctx;
		memset(&cctx, 0, sizeof(cctx));
		cctx.cancel = cancel;
		cctx.generation = generation;
		cctx.shown_generation = shown_gen;
		cctx.deadline_ns = sys_monotonic_ns() + UINT64_C(2500000000);
		cctx.check_shown = true;

		dd_progress progress;
		memset(&progress, 0, sizeof(progress));
		progress.report = sid_progress_cb;
		progress.ctx = &cctx;

		dd_arena scratch;
		dd_arena_init_growable(&scratch, iw3_alloc(), 256u * 1024u);
		c64_sid_length length;
		memset(&length, 0, sizeof(length));

		const dd_status st = c64_sid_find_length(NULL, &reader, song > 0 ? (uint32_t)song : 0u, &roms, &progress,
		                                         &scratch, &length);
		dd_arena_free(&scratch);
		sys_file_close(&file);

		const bool aborted = (cancel != NULL && iw3_cancelled(cancel, generation)) ||
		                     sys_atomic_load_u32(&g_shown_generation) != shown_gen;
		if (st == DD_OK && !aborted)
		{
			render = iw3_own_sid_render(path, song, c64_sid_heard_seconds(length));
			if (render != NULL)
			{
				c64_sid_render_set_length(render->render, length);
			}
		}
		else if (cctx.timed_out && !aborted)
		{
			render = iw3_own_sid_render(path, song, (double)C64_SID_TUNE_SECONDS);
		}
	}

	sys_mutex_lock_exclusive(&g_shown_mutex);
	const bool still_cur = sys_atomic_load_u32(&g_shown_generation) == shown_gen && iw3_text_ieq(g_shown.path, path);
	if (still_cur)
	{
		g_shown.scanning = false;
	}
	const bool kept = still_cur && (cancel == NULL || !iw3_cancelled(cancel, generation));
	if (kept && render != NULL)
	{
		iw3_av_sid_render_release(g_shown.sid);
		g_shown.sid = iw3_av_sid_render_retain(render);
	}
	sys_mutex_unlock_exclusive(&g_shown_mutex);

	iw3_rendered_audio_stream* s = kept && render != NULL ? iw3_open_sid_audio_stream(render) : NULL;
	iw3_av_sid_render_release(render);
	return s;
}

iw3_rendered_audio_stream* iw3_retro_rendered_stream(dd_string path, const iw3_cancel* cancel, uint32_t generation)
{
	if (iw3_retro_is_sid(path))
	{
		sys_mutex_lock_shared(&g_shown_mutex);
		const bool is_shown = iw3_text_ieq(g_shown.path, path);
		sys_mutex_unlock_shared(&g_shown_mutex);
		if (is_shown)
		{
			return shown_sid_stream(path, cancel, generation);
		}
		iw3_av_sid_render* render = iw3_own_sid_render(path, 0, (double)C64_SID_TUNE_SECONDS);
		iw3_rendered_audio_stream* s = iw3_open_sid_audio_stream(render);
		iw3_av_sid_render_release(render);
		return s;
	}

	if (iw3_retro_is_tracker(path))
	{
		iw3_tracker_tune_render* render = iw3_tracker_tune_render_create(path, NULL);
		if (render == NULL)
		{
			return NULL;
		}
		sys_mutex_lock_exclusive(&g_shown_mutex);
		if (iw3_text_ieq(g_shown.path, path))
		{
			if (g_shown.tracker_count >= IW3_RETRO_TRACKED_RENDERS)
			{
				iw3_tracker_tune_render_release(g_shown.trackers[0]);
				for (size_t i = 1; i < g_shown.tracker_count; ++i)
				{
					g_shown.trackers[i - 1u] = g_shown.trackers[i];
				}
				--g_shown.tracker_count;
			}
			g_shown.trackers[g_shown.tracker_count++] = iw3_tracker_tune_render_retain(render);
		}
		sys_mutex_unlock_exclusive(&g_shown_mutex);

		iw3_rendered_audio_stream* s = iw3_open_tracker_audio_stream(render);
		iw3_tracker_tune_render_release(render);
		return s;
	}

	return NULL;
}

static int32_t release_year(const char* released)
{
	if (released == NULL)
	{
		return 0;
	}
	for (size_t i = 0; i < 4; ++i)
	{
		if (released[i] < '0' || released[i] > '9')
		{
			return 0;
		}
	}
	const int32_t year = (released[0] - '0') * 1000 + (released[1] - '0') * 100 + (released[2] - '0') * 10 +
	                     (released[3] - '0');
	return (year >= 1980 && year < 2100) ? year : 0;
}

void iw3_retro_describe(dd_string path, iw3_item_metadata* metadata)
{
	if (metadata == NULL)
	{
		return;
	}

	if (iw3_retro_is_sid(path))
	{
		sys_file file;
		memset(&file, 0, sizeof(file));
		sys_open_mode mode;
		memset(&mode, 0, sizeof(mode));
		mode.access = SYS_ACCESS_READ;
		mode.disposition = SYS_OPEN_EXISTING;
		mode.share = SYS_SHARE_ALL;
		mode.sequential = true;

		if (sys_file_open(path, mode, &file, NULL) != DD_OK)
		{
			return;
		}

		const dd_allocator* alloc = iw3_alloc();
		uint8_t* bytes = (uint8_t*)alloc->alloc(alloc->ctx, C64_SID_FILE_MAX);
		if (bytes != NULL)
		{
			size_t got = 0;
			if (sys_file_read_at(&file, 0, dd_slice_of(bytes, C64_SID_FILE_MAX), &got, NULL) == DD_OK && got > 0)
			{
				c64_sid_tune tune;
				memset(&tune, 0, sizeof(tune));
				if (c64_read_sid_tune(dd_view_of(bytes, got), &tune) == DD_OK)
				{
					c64_sid_header_texts texts;
					memset(&texts, 0, sizeof(texts));
					texts = c64_sid_read_header_texts(dd_view_of(bytes, got));
					if (texts.title[0] != '\0')
					{
						metadata->title = iw3_intern(iw3_cs(texts.title));
					}
					if (texts.author[0] != '\0')
					{
						metadata->artist = iw3_intern(iw3_cs(texts.author));
					}
					const int32_t year = release_year(texts.released);
					if (year != 0)
					{
						metadata->year = (uint16_t)year;
					}
					metadata->codec = iw3_intern(c64_sid_chip_name(tune.chip_8580));
					metadata->audio_codec = metadata->codec;
				}
			}
			alloc->free(alloc->ctx, bytes, C64_SID_FILE_MAX);
		}
		sys_file_close(&file);
		return;
	}

	if (iw3_retro_is_tracker(path))
	{
		iw3_tracker_tune_render* render = iw3_tracker_tune_render_create(path, NULL);
		if (render == NULL)
		{
			return;
		}
		if (iw3_tracker_tune_render_load(render))
		{
			const iw3_tracker_tune_details* details = iw3_tracker_tune_render_details(render);
			if (details != NULL)
			{
				if (details->title.len != 0)
				{
					metadata->title = iw3_intern(details->title);
				}
				if (details->artist.len != 0)
				{
					metadata->artist = iw3_intern(details->artist);
				}
				if (details->type.len != 0)
				{
					metadata->codec = iw3_intern(details->type);
					metadata->audio_codec = metadata->codec;
				}
				iw3_tracker_tune_details_release(details);
			}
		}
		iw3_tracker_tune_render_release(render);
	}
}
