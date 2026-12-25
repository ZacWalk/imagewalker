// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Plays a file's pictures and sound through libdesktop's audio output and iw3_image frames:
// a thread decodes the pictures into a short queue, another decodes the sound into the output and keeps
// the clock by what it has played, and a third shows each picture when the clock reaches it. The subtitles
// shown are read beside the pictures from one of the file's streams, or whole from a file beside it (MediaPlayer.cpp).

#include "av_player.h"
#include "av_visualizer.h"

#include "libdesktop/draw/surface.h"
#include "libdesktop/platform/image.h"
#include "libdesktop/platform/system.h"
#include "libdesktop/sys/settings.h"
#include "libdesktop/sys/atomic.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/listing.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/sync.h"
#include "libdesktop/sys/thread.h"
#include "libdesktop/sys/time.h"
#include "libdesktop/text/compare.h"

#include <stdio.h>
#include <string.h>

/* ---- Constants ----------------------------------------------------------------------------------------------- */

enum
{
	IW3_FRAMES_AHEAD = 6,
	IW3_STATUS_INTERVAL_MS = 100,
	IW3_IDLE_WAIT_MS = 250,
	IW3_PRESENT_WAIT_MS = 20,
	IW3_AUDIO_WAIT_MS = 20,
	IW3_AUDIO_READS_PER_LOOP = 16,
	IW3_SHARED_PLAYER_LINK = IW3_SHARED_FIRST_MODULE + 12,
	IW3_SHARED_AV_SESSION = IW3_SHARED_FIRST_MODULE + 13
};

static const int64_t IW3_SOUND_AHEAD_TICKS = IW3_TICKS_PER_SECOND / 4;
static const int64_t IW3_SOUND_PRIMED_TICKS = IW3_TICKS_PER_SECOND / 5;
static const int64_t IW3_LONGEST_LEAD_IN_TICKS = (int64_t)IW3_TICKS_PER_SECOND * 5;
static const int64_t IW3_SCRUB_WALK_TICKS = (int64_t)IW3_TICKS_PER_SECOND * 2;
static const double IW3_RING_SECONDS = 0.25;
static const float IW3_LOUDEST_GAIN = 8.0f;

/* ---- Media helpers ------------------------------------------------------------------------------------------- */

static iw3_audio_scope_sample_format scope_sample_format(iw3_media_sample_format fmt)
{
	switch (fmt)
	{
	case IW3_MEDIA_SAMPLE_INT16: return IW3_AUDIO_SCOPE_S16;
	case IW3_MEDIA_SAMPLE_INT32: return IW3_AUDIO_SCOPE_S32;
	case IW3_MEDIA_SAMPLE_FLOAT32:
	default: return IW3_AUDIO_SCOPE_F32;
	}
}

/* ---- Resume positions ---------------------------------------------------------------------------------------- */

typedef struct iw3_resume_entry
{
	dd_string path; /* interned */
	int64_t position;
} iw3_resume_entry;

typedef struct iw3_resume_state
{
	sys_mutex mutex;
	iw3_resume_entry entries[IW3_RESUME_POSITIONS_MAX];
	size_t count;
} iw3_resume_state;

static iw3_resume_state resume_state;

static bool paths_equal(dd_string a, dd_string b)
{
	return iw3_text_ieq(a, b);
}

void iw3_resume_positions_remember(dd_string path, int64_t position, int64_t duration)
{
	if (path.len == 0)
	{
		return;
	}
	dd_string interned = iw3_intern(path);
	sys_mutex_lock_exclusive(&resume_state.mutex);
	for (size_t i = 0; i < resume_state.count;)
	{
		if (paths_equal(resume_state.entries[i].path, interned))
		{
			if (i + 1 < resume_state.count)
			{
				memmove(&resume_state.entries[i], &resume_state.entries[i + 1],
				        (resume_state.count - i - 1) * sizeof(iw3_resume_entry));
			}
			resume_state.count -= 1;
		}
		else
		{
			i += 1;
		}
	}
	if (iw3_should_resume_at(duration, position))
	{
		if (resume_state.count == IW3_RESUME_POSITIONS_MAX)
		{
			memmove(&resume_state.entries[0], &resume_state.entries[1],
			        (IW3_RESUME_POSITIONS_MAX - 1) * sizeof(iw3_resume_entry));
			resume_state.count -= 1;
		}
		resume_state.entries[resume_state.count].path = interned;
		resume_state.entries[resume_state.count].position = position;
		resume_state.count += 1;
	}
	sys_mutex_unlock_exclusive(&resume_state.mutex);
}

bool iw3_resume_positions_at(dd_string path, int64_t duration, int64_t* out_position)
{
	if (out_position == NULL || path.len == 0)
	{
		return false;
	}
	sys_mutex_lock_shared(&resume_state.mutex);
	bool found = false;
	for (size_t i = 0; i < resume_state.count; ++i)
	{
		if (paths_equal(resume_state.entries[i].path, path))
		{
			if (iw3_should_resume_at(duration, resume_state.entries[i].position))
			{
				*out_position = resume_state.entries[i].position;
				found = true;
			}
			break;
		}
	}
	sys_mutex_unlock_shared(&resume_state.mutex);
	return found;
}

void iw3_resume_positions_forget(dd_string path)
{
	if (path.len == 0)
	{
		return;
	}
	sys_mutex_lock_exclusive(&resume_state.mutex);
	for (size_t i = 0; i < resume_state.count;)
	{
		if (paths_equal(resume_state.entries[i].path, path))
		{
			if (i + 1 < resume_state.count)
			{
				memmove(&resume_state.entries[i], &resume_state.entries[i + 1],
				        (resume_state.count - i - 1) * sizeof(iw3_resume_entry));
			}
			resume_state.count -= 1;
		}
		else
		{
			i += 1;
		}
	}
	sys_mutex_unlock_exclusive(&resume_state.mutex);
}

size_t iw3_resume_positions_size(void)
{
	sys_mutex_lock_shared(&resume_state.mutex);
	size_t count = resume_state.count;
	sys_mutex_unlock_shared(&resume_state.mutex);
	return count;
}

void iw3_resume_positions_reset(void)
{
	sys_mutex_lock_exclusive(&resume_state.mutex);
	resume_state.count = 0;
	sys_mutex_unlock_exclusive(&resume_state.mutex);
}

/* ---- Audio helpers ------------------------------------------------------------------------------------------- */

static float gain_of(float volume)
{
	if (volume <= 1.0f)
	{
		return 1.0f;
	}
	float clamped = volume < IW3_LOUDEST_VOLUME ? volume : IW3_LOUDEST_VOLUME;
	return 1.0f + (clamped - 1.0f) * (IW3_LOUDEST_GAIN - 1.0f);
}

static void amplify_samples(dd_slice_u8 samples, iw3_media_sample_format format, float gain)
{
	switch (format)
	{
	case IW3_MEDIA_SAMPLE_FLOAT32:
		for (size_t at = 0; at + sizeof(float) <= samples.len; at += sizeof(float))
		{
			float v = 0.0f;
			memcpy(&v, samples.p + at, sizeof v);
			v = iw3_clamp_f32(v * gain, -1.0f, 1.0f);
			memcpy(samples.p + at, &v, sizeof v);
		}
		break;
	case IW3_MEDIA_SAMPLE_INT16:
		for (size_t at = 0; at + sizeof(int16_t) <= samples.len; at += sizeof(int16_t))
		{
			int16_t v = 0;
			memcpy(&v, samples.p + at, sizeof v);
			float scaled = iw3_clamp_f32((float)v * gain, -32768.0f, 32767.0f);
			int16_t out = (int16_t)scaled;
			memcpy(samples.p + at, &out, sizeof out);
		}
		break;
	case IW3_MEDIA_SAMPLE_INT32:
		for (size_t at = 0; at + sizeof(int32_t) <= samples.len; at += sizeof(int32_t))
		{
			int32_t v = 0;
			memcpy(&v, samples.p + at, sizeof v);
			double scaled = iw3_clamp_f64((double)v * (double)gain, -2147483648.0, 2147483647.0);
			int32_t out = (int32_t)scaled;
			memcpy(samples.p + at, &out, sizeof out);
		}
		break;
	}
}

static bool pcm_format_from_output(pf_audio_format output, iw3_media_audio_format* out)
{
	memset(out, 0, sizeof *out);
	out->sample_rate = output.sample_rate;
	out->channels = output.channels;
	out->channel_mask = output.channel_mask;
	switch ((pf_sample_format)output.sample_format)
	{
	case PF_SAMPLE_F32: out->format = IW3_MEDIA_SAMPLE_FLOAT32; break;
	case PF_SAMPLE_S16: out->format = IW3_MEDIA_SAMPLE_INT16; break;
	case PF_SAMPLE_S32: out->format = IW3_MEDIA_SAMPLE_INT32; break;
	case PF_SAMPLE_NONE:
	default: return false;
	}
	return out->sample_rate != 0 && out->channels != 0;
}

static dd_string speech_language(const iw3_media_info* info, int32_t audio)
{
	const iw3_media_stream_info* first = NULL;
	for (size_t i = 0; i < info->streams.count; ++i)
	{
		const iw3_media_stream_info* s = (const iw3_media_stream_info*)iw3_array_at(&info->streams, i);
		if (s->kind != IW3_MEDIA_STREAM_AUDIO || !s->playable)
		{
			continue;
		}
		if (audio >= 0 ? s->index == audio : s->is_default)
		{
			return s->language;
		}
		if (first == NULL)
		{
			first = s;
		}
	}
	return first != NULL ? first->language : iw3_string_empty();
}

/* ---- Media clock --------------------------------------------------------------------------------------------- */

typedef struct iw3_av_clock
{
	sys_mutex mutex;
	int64_t media;
	uint64_t at_ns;
	bool running;
} iw3_av_clock;

static int64_t clock_now(const iw3_av_clock* c)
{
	sys_mutex_lock_shared((sys_mutex*)(uintptr_t)&c->mutex);
	int64_t res = c->media;
	if (c->running)
	{
		uint64_t elapsed_ns = sys_monotonic_ns() - c->at_ns;
		res += (int64_t)(elapsed_ns / 100u);
	}
	sys_mutex_unlock_shared((sys_mutex*)(uintptr_t)&c->mutex);
	return res;
}

static void clock_set(iw3_av_clock* c, int64_t media, bool running)
{
	sys_mutex_lock_exclusive(&c->mutex);
	c->media = media;
	c->at_ns = sys_monotonic_ns();
	c->running = running;
	sys_mutex_unlock_exclusive(&c->mutex);
}

static void clock_run(iw3_av_clock* c, bool running)
{
	int64_t media = clock_now(c);
	clock_set(c, media, running);
}

/* ---- Decoder source wrappers --------------------------------------------------------------------------------- */

typedef struct iw3_av_video_source
{
	iw3_media_video_reader* bundled;
	iw3_media_system_decoder* sys;
} iw3_av_video_source;

typedef struct iw3_av_audio_source
{
	iw3_media_audio_reader* bundled;
	iw3_media_system_decoder* sys;
} iw3_av_audio_source;

static void video_source_destroy(iw3_av_video_source* v)
{
	if (v->bundled != NULL)
	{
		iw3_media_video_reader_destroy(v->bundled);
		v->bundled = NULL;
	}
	if (v->sys != NULL)
	{
		iw3_media_system_decoder_destroy(v->sys);
		v->sys = NULL;
	}
}

static void audio_source_destroy(iw3_av_audio_source* a)
{
	if (a->bundled != NULL)
	{
		iw3_media_audio_reader_destroy(a->bundled);
		a->bundled = NULL;
	}
	if (a->sys != NULL)
	{
		iw3_media_system_decoder_destroy(a->sys);
		a->sys = NULL;
	}
}

static iw3_media_read_result video_source_read(iw3_av_video_source* v, iw3_media_video_frame* frame)
{
	if (v->bundled != NULL)
	{
		/* The compositor scales resident frames; the software decoder's 1080p cap is not a playback limit. */
		const ld_size no_limit = {INT32_MAX, INT32_MAX};
		return iw3_media_video_reader_read(v->bundled, frame, no_limit);
	}
	return iw3_media_system_decoder_read_video(v->sys, frame);
}

static bool video_source_seek(iw3_av_video_source* v, int64_t time)
{
	if (v->bundled != NULL)
	{
		return iw3_media_video_reader_seek(v->bundled, time);
	}
	return iw3_media_system_decoder_seek(v->sys, time);
}

static dd_string video_source_error(const iw3_av_video_source* v, dd_slice_u8 out)
{
	dd_string msg = v->bundled != NULL ? iw3_media_video_reader_error(v->bundled)
	                                   : iw3_media_system_decoder_error(v->sys);
	return iw3_text_copy(out, msg);
}

static bool audio_source_convert(iw3_av_audio_source* a, const iw3_media_audio_format* fmt)
{
	if (a->bundled != NULL)
	{
		return iw3_media_audio_reader_decode_audio(a->bundled, fmt);
	}
	return iw3_media_system_decoder_decode_audio(a->sys, fmt);
}

static iw3_media_read_result audio_source_read(iw3_av_audio_source* a, iw3_media_audio_block* block)
{
	if (a->bundled != NULL)
	{
		return iw3_media_audio_reader_read(a->bundled, block);
	}
	return iw3_media_system_decoder_read_audio(a->sys, block);
}

static bool audio_source_seek(iw3_av_audio_source* a, int64_t time)
{
	if (a->bundled != NULL)
	{
		return iw3_media_audio_reader_seek(a->bundled, time);
	}
	return iw3_media_system_decoder_seek(a->sys, time);
}

static dd_string audio_source_error(const iw3_av_audio_source* a, dd_slice_u8 out)
{
	dd_string msg = a->bundled != NULL ? iw3_media_audio_reader_error(a->bundled)
	                                   : iw3_media_system_decoder_error(a->sys);
	return iw3_text_copy(out, msg);
}

/* ---- Session & player link ----------------------------------------------------------------------------------- */

typedef struct iw3_av_player_link
{
	iw3_shared shared; /* IW3_SHARED_PLAYER_LINK */
	sys_mutex mutex;
	iw3_av_player* player;
	uint32_t picture_posted; /* atomic: a picture post is on its way to the UI thread */
} iw3_av_player_link;

/* The session's failure, its block made with the session so the one report the player must hear needs no allocation
   when it fails, and goes as a parcel, which no full mailbox can refuse. */
typedef struct iw3_av_failure_parcel
{
	iw3_ui_parcel parcel;
	const iw3_av_player_link* link; /* retained */
	char message[IW3_LINE_CAP];
} iw3_av_failure_parcel;

struct iw3_av_session
{
	iw3_shared shared; /* IW3_SHARED_AV_SESSION */

	dd_string path; /* interned */
	const iw3_av_player_link* link;
	iw3_av_open_options options;
	iw3_video_output output;
	char output_id[128];
	iw3_audio_scope* scope; /* owned by player */
	iw3_av_host host;

	iw3_cancel stop_cancel;
	uint32_t stop_gen;

	sys_mutex mutex;
	iw3_av_clock clock;
	float volume;
	bool muted;
	bool playing;
	bool scrubbing;
	iw3_playback_state state;
	uint64_t generation;
	int64_t target;
	bool has_video;
	bool has_sound;
	bool sound_clock;
	bool can_seek;
	bool has_duration;
	int64_t duration;
	iw3_playable_stream streams[IW3_MAX_PLAYABLE_STREAMS];
	size_t stream_count;
	char notice[IW3_LINE_CAP];
	char audio_output[128];

	iw3_array frames; /* iw3_media_video_frame */
	bool video_ended;
	bool target_queued;
	bool presented;
	int64_t shown_until;
	bool audio_ended;
	int64_t sound_end;
	int64_t last_frame_time;
	bool report_now;

	iw3_array subtitles; /* iw3_media_subtitle_event */
	iw3_subtitle_events rendered_subtitles;
	uint64_t subtitle_generation;
	bool file_captions;
	iw3_array file_lines; /* iw3_media_subtitle_event */

	sys_mutex picture_mutex;
	const iw3_image* picture;
	uint32_t picture_gen;
	uint32_t presented_gen;
	uint32_t texture_gen;
	draw_texture_ref last_texture_ref;
	bool picture_retry; /* a refused picture post, retried by the presenter */

	iw3_av_failure_parcel* failure; /* until sent */
	uint32_t failure_sent;          /* atomic */

	iw3_av_audio_source audio_source;

	sys_thread video_thread;
	sys_thread presenter_thread;
	sys_thread audio_thread;
	sys_event video_wake;
	sys_event presenter_wake;
	sys_event audio_wake;
	bool video_started;
	bool presenter_started;
	bool audio_started;
	uint32_t stopping; /* atomic */
};

struct iw3_av_player
{
	iw3_av_host host;
	iw3_av_status_fn on_status;
	void* on_status_ctx;
	iw3_av_picture_fn on_picture;
	void* on_picture_ctx;

	iw3_playback_status status;
	dd_string path; /* interned */
	iw3_av_open_options options;
	iw3_playback_options playback_options;
	float volume;
	bool muted;
	char output_id[128];
	int32_t turn;
	uint64_t session_version;

	iw3_av_player_link* link;
	iw3_av_session* session;
	iw3_audio_scope* scope;
	const iw3_image* picture;
	uint32_t picture_gen;
};

/* ---- UI post payloads ---------------------------------------------------------------------------------------- */

typedef struct iw3_av_status_post
{
	const iw3_av_player_link* link; /* retained */
	iw3_playback_status* status;
} iw3_av_status_post;

typedef struct iw3_av_picture_post
{
	const iw3_av_player_link* link; /* retained */
} iw3_av_picture_post;

static void player_reported(iw3_av_player* player, const iw3_playback_status* status);
static void player_failed(iw3_av_player* player, dd_string error);
static void player_show_picture(iw3_av_player* player);

static void on_status_post(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_av_status_post))
	{
		return;
	}
	iw3_av_status_post msg;
	memcpy(&msg, payload.p, sizeof msg);
	sys_mutex_lock_exclusive((sys_mutex*)(uintptr_t)&msg.link->mutex);
	iw3_av_player* player = msg.link->player;
	if (player != NULL && msg.status != NULL)
	{
		player_reported(player, msg.status);
	}
	sys_mutex_unlock_exclusive((sys_mutex*)(uintptr_t)&msg.link->mutex);
	if (msg.status != NULL)
	{
		dd_free(iw3_alloc_process(), msg.status, sizeof(iw3_playback_status));
	}
	iw3_shared_release(&msg.link->shared);
}

static void discard_status_post(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_av_status_post))
	{
		return;
	}
	iw3_av_status_post msg;
	memcpy(&msg, payload.p, sizeof msg);
	if (msg.status != NULL)
	{
		dd_free(iw3_alloc_process(), msg.status, sizeof(iw3_playback_status));
	}
	iw3_shared_release(&msg.link->shared);
}

static const iw3_disposable_task status_post_task = {on_status_post, discard_status_post};

static void on_failure_parcel(iw3_ui_parcel* parcel)
{
	iw3_av_failure_parcel* msg = (iw3_av_failure_parcel*)parcel;
	iw3_av_player_link* link = (iw3_av_player_link*)(uintptr_t)msg->link;
	sys_mutex_lock_exclusive(&link->mutex);
	iw3_av_player* player = link->player;
	link->player = NULL;
	sys_mutex_unlock_exclusive(&link->mutex);
	if (player != NULL)
	{
		player_failed(player, iw3_text_of(dd_view_of(msg->message, sizeof msg->message)));
	}
	iw3_shared_release(&link->shared);
	dd_free(iw3_alloc_process(), msg, sizeof *msg);
}

static void on_picture_post(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_av_picture_post))
	{
		return;
	}
	iw3_av_picture_post msg;
	memcpy(&msg, payload.p, sizeof msg);
	iw3_av_player_link* link = (iw3_av_player_link*)(uintptr_t)msg.link;
	sys_mutex_lock_exclusive(&link->mutex);
	/* Cleared before the picture is taken, so a newer one the session shows from now on posts again. */
	sys_atomic_store_u32(&link->picture_posted, 0);
	iw3_av_player* player = link->player;
	if (player != NULL)
	{
		player_show_picture(player);
	}
	sys_mutex_unlock_exclusive(&link->mutex);
	iw3_shared_release(&link->shared);
}

static void discard_picture_post(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_av_picture_post))
	{
		return;
	}
	iw3_av_picture_post msg;
	memcpy(&msg, payload.p, sizeof msg);
	iw3_av_player_link* link = (iw3_av_player_link*)(uintptr_t)msg.link;
	sys_atomic_store_u32(&link->picture_posted, 0);
	iw3_shared_release(&link->shared);
}

static const iw3_disposable_task picture_post_task = {on_picture_post, discard_picture_post};

/* Posts a status the session owns; false when it was refused, the status then freed, for the presenter to report
   again at its next pass. */
static bool session_post_status_owned(const iw3_av_session* ses, iw3_playback_status* status)
{
	iw3_av_status_post msg;
	msg.link = (const iw3_av_player_link*)iw3_shared_retain(&ses->link->shared);
	msg.status = status;
	if (iw3_av_host_queue_ui(&ses->host, &status_post_task, IW3_PAYLOAD(msg)) != DD_OK)
	{
		dd_free(iw3_alloc_process(), status, sizeof(iw3_playback_status));
		iw3_shared_release(&msg.link->shared);
		return false;
	}
	return true;
}

/* Reports the session's first failure to its player, which shuts it down; a later one adds nothing. Any thread. */
static void session_post_failure(iw3_av_session* ses, dd_string error)
{
	if (sys_atomic_exchange_u32(&ses->failure_sent, 1) != 0)
	{
		return;
	}
	iw3_av_failure_parcel* msg = ses->failure;
	ses->failure = NULL;
	if (msg == NULL)
	{
		return;
	}
	iw3_text_copy(dd_slice_of(msg->message, sizeof msg->message), error);
	msg->link = (const iw3_av_player_link*)iw3_shared_retain(&ses->link->shared);
	iw3_ui_post_parcel(&msg->parcel, on_failure_parcel);
}

/* Under the session's mutex. A refused post is retried by the presenter at its next pass: a paused or scrubbed
   picture may be the last the session shows. */
static void session_post_picture_locked(iw3_av_session* ses)
{
	iw3_av_player_link* link = (iw3_av_player_link*)(uintptr_t)ses->link;
	if (sys_atomic_exchange_u32(&link->picture_posted, 1) != 0)
	{
		return;
	}
	iw3_av_picture_post msg;
	msg.link = (const iw3_av_player_link*)iw3_shared_retain(&link->shared);
	if (iw3_av_host_queue_ui(&ses->host, &picture_post_task, IW3_PAYLOAD(msg)) != DD_OK)
	{
		sys_atomic_store_u32(&link->picture_posted, 0);
		iw3_shared_release(&msg.link->shared);
		ses->picture_retry = true;
	}
}

/* ---- Session internals --------------------------------------------------------------------------------------- */

static bool session_stopping(const iw3_av_session* ses)
{
	return sys_atomic_load_u32(&ses->stopping) != 0 || iw3_async_exiting() ||
	       iw3_cancelled(&ses->stop_cancel, ses->stop_gen);
}

static void session_wake_video(const iw3_av_session* ses)
{
	if (ses->video_wake.native != 0)
	{
		sys_event_set((sys_event*)(uintptr_t)&ses->video_wake);
	}
}

static void session_wake_presenter(const iw3_av_session* ses)
{
	if (ses->presenter_wake.native != 0)
	{
		sys_event_set((sys_event*)(uintptr_t)&ses->presenter_wake);
	}
}

static void session_wake_sound(const iw3_av_session* ses)
{
	if (ses->audio_wake.native != 0)
	{
		sys_event_set((sys_event*)(uintptr_t)&ses->audio_wake);
	}
}

static void session_wake_all(const iw3_av_session* ses)
{
	session_wake_video(ses);
	session_wake_presenter(ses);
	session_wake_sound(ses);
}

static void session_clear_frames_locked(iw3_av_session* ses)
{
	for (size_t i = 0; i < ses->frames.count; ++i)
	{
		iw3_media_video_frame* f = (iw3_media_video_frame*)iw3_array_at(&ses->frames, i);
		if (f->picture != NULL)
		{
			iw3_image_release(f->picture);
			f->picture = NULL;
		}
	}
	iw3_array_clear(&ses->frames);
}

static void session_restart_locked(iw3_av_session* ses, int64_t time)
{
	ses->generation += 1;
	ses->target = time;
	ses->scrubbing = false;
	session_clear_frames_locked(ses);
	ses->video_ended = !ses->has_video;
	ses->target_queued = false;
	ses->presented = false;
	ses->audio_ended = !ses->has_sound;
	ses->shown_until = time;
	clock_set(&ses->clock, time, false);
}

static void session_status_locked(const iw3_av_session* ses, iw3_playback_status* st)
{
	memset(st, 0, sizeof *st);
	st->state = ses->state;
	st->duration = ses->duration;
	st->has_duration = ses->has_duration;
	st->can_seek = ses->can_seek;
	st->has_video = ses->has_video;
	st->has_audio = ses->has_sound;
	st->scrubbing = ses->scrubbing;
	iw3_text_copy(dd_slice_of(st->notice, sizeof st->notice), iw3_text_of(dd_view_of(ses->notice, sizeof ses->notice)));
	st->stream_count = ses->stream_count;
	for (size_t i = 0; i < ses->stream_count; ++i)
	{
		st->streams[i] = ses->streams[i];
	}
	st->volume = ses->volume;
	st->muted = ses->muted;
	iw3_text_copy(dd_slice_of(st->audio_output, sizeof st->audio_output),
	              iw3_text_of(dd_view_of(ses->audio_output, sizeof ses->audio_output)));
	int64_t pos = ses->scrubbing ? ses->target : clock_now(&ses->clock);
	if (pos < 0)
	{
		pos = 0;
	}
	st->position = ses->has_duration && pos > ses->duration ? ses->duration : pos;
	if (ses->state == IW3_PLAYBACK_ENDED && ses->has_duration)
	{
		st->position = ses->duration;
	}
}

static bool session_wants_picture_locked(const iw3_av_session* ses)
{
	if (ses->video_ended)
	{
		return false;
	}
	if (ses->playing && !ses->scrubbing)
	{
		return ses->frames.count < IW3_FRAMES_AHEAD;
	}
	return !ses->target_queued;
}

static void session_show_locked(iw3_av_session* ses, iw3_media_video_frame* frame)
{
	int64_t dur = frame->duration > 0 ? frame->duration : 0;
	ses->shown_until = frame->time + dur;
	sys_mutex_lock_exclusive(&ses->picture_mutex);
	if (ses->picture != NULL)
	{
		iw3_image_release(ses->picture);
	}
	ses->picture = frame->picture;
	ses->picture_gen += 1;
	frame->picture = NULL;
	sys_mutex_unlock_exclusive(&ses->picture_mutex);
	session_post_picture_locked(ses);
}

static bool session_finished_locked(const iw3_av_session* ses)
{
	if (!ses->video_ended || ses->frames.count != 0 || !ses->audio_ended)
	{
		return false;
	}
	int64_t now = clock_now(&ses->clock);
	return now >= ses->shown_until && (!ses->has_sound || now >= ses->sound_end);
}

static void session_finish_locked(iw3_av_session* ses)
{
	ses->playing = false;
	ses->state = IW3_PLAYBACK_ENDED;
	clock_set(&ses->clock, ses->has_duration ? ses->duration : clock_now(&ses->clock), false);
	ses->report_now = true;
	session_wake_sound(ses);
}

static void session_lose_sound(iw3_av_session* ses, dd_string reason)
{
	iw3_log(iw3_cs("media"), reason);
	sys_mutex_lock_exclusive(&ses->mutex);
	if (!ses->has_video)
	{
		sys_mutex_unlock_exclusive(&ses->mutex);
		session_post_failure(ses, reason);
		return;
	}
	iw3_text_copy(dd_slice_of(ses->notice, sizeof ses->notice), reason);
	iw3_text_append(dd_slice_of(ses->notice, sizeof ses->notice), iw3_cs(" Continuing without sound."));
	ses->has_sound = false;
	ses->sound_clock = false;
	ses->audio_ended = true;
	clock_run(&ses->clock, ses->playing && !ses->scrubbing);
	ses->report_now = true;
	session_wake_presenter(ses);
	sys_mutex_unlock_exclusive(&ses->mutex);
}

static void session_presenter_main(void* ctx)
{
	iw3_av_session* ses = (iw3_av_session*)ctx;
	sys_thread_set_name(iw3_cs("media presenter"));
	uint64_t reported_ns = sys_monotonic_ns();

	for (;;)
	{
		sys_mutex_lock_exclusive(&ses->mutex);
		if (session_stopping(ses))
		{
			sys_mutex_unlock_exclusive(&ses->mutex);
			return;
		}
		uint32_t wait_ms = ses->playing ? IW3_PRESENT_WAIT_MS : IW3_IDLE_WAIT_MS;
		if (ses->picture_retry)
		{
			ses->picture_retry = false;
			session_post_picture_locked(ses);
		}
		if (ses->frames.count > 0)
		{
			iw3_media_video_frame* front = (iw3_media_video_frame*)iw3_array_at(&ses->frames, 0);
			bool immediate = !ses->presented || front->early || ses->scrubbing;
			if (immediate)
			{
				iw3_media_video_frame frame = *front;
				iw3_array_remove(&ses->frames, 0);
				if (!frame.early && !ses->presented)
				{
					ses->presented = true;
					if (!ses->sound_clock && ses->playing && !ses->scrubbing)
					{
						clock_set(&ses->clock, ses->target, true);
					}
				}
				session_show_locked(ses, &frame);
				if (frame.picture != NULL)
				{
					iw3_image_release(frame.picture);
				}
				sys_mutex_unlock_exclusive(&ses->mutex);
				continue;
			}
			if (ses->playing)
			{
				int64_t now = clock_now(&ses->clock);
				while (ses->frames.count > 1)
				{
					iw3_media_video_frame* second = (iw3_media_video_frame*)iw3_array_at(&ses->frames, 1);
					if (second->time > now)
					{
						break;
					}
					iw3_media_video_frame* dropped = (iw3_media_video_frame*)iw3_array_at(&ses->frames, 0);
					if (dropped->picture != NULL)
					{
						iw3_image_release(dropped->picture);
					}
					iw3_array_remove(&ses->frames, 0);
				}
				front = (iw3_media_video_frame*)iw3_array_at(&ses->frames, 0);
				if (front->time <= now)
				{
					iw3_media_video_frame frame = *front;
					iw3_array_remove(&ses->frames, 0);
					session_show_locked(ses, &frame);
					if (frame.picture != NULL)
					{
						iw3_image_release(frame.picture);
					}
					session_wake_video(ses);
					sys_mutex_unlock_exclusive(&ses->mutex);
					continue;
				}
				int64_t due_ms = (front->time - now) / (IW3_TICKS_PER_SECOND / 1000);
				if (due_ms < 1)
				{
					due_ms = 1;
				}
				if (due_ms < (int64_t)wait_ms)
				{
					wait_ms = (uint32_t)due_ms;
				}
			}
		}
		if (ses->playing && session_finished_locked(ses))
		{
			session_finish_locked(ses);
		}
		uint64_t now_ns = sys_monotonic_ns();
		if (ses->report_now || (ses->playing && (now_ns - reported_ns) >= (uint64_t)IW3_STATUS_INTERVAL_MS * 1000000u))
		{
			ses->report_now = false;
			reported_ns = now_ns;
			iw3_playback_status* st = (iw3_playback_status*)dd_alloc(iw3_alloc_process(), sizeof(iw3_playback_status));
			if (st != NULL)
			{
				session_status_locked(ses, st);
			}
			else
			{
				ses->report_now = true;
			}
			sys_mutex_unlock_exclusive(&ses->mutex);
			if (st != NULL && !session_post_status_owned(ses, st))
			{
				/* Reported again at the next pass, after the wait: a dropped final status would leave the player
				   showing playback that has ended. */
				sys_mutex_lock_exclusive(&ses->mutex);
				ses->report_now = true;
				sys_mutex_unlock_exclusive(&ses->mutex);
			}
		}
		else
		{
			sys_mutex_unlock_exclusive(&ses->mutex);
		}
		(void)sys_event_wait(&ses->presenter_wake, wait_ms);
	}
}

static void session_audio_main(void* ctx)
{
	iw3_av_session* ses = (iw3_av_session*)ctx;
	sys_thread_set_name(iw3_cs("media sound"));

	pf_audio_output output;
	memset(&output, 0, sizeof output);
	dd_status st = pf_audio_output_open(iw3_cs(ses->output_id), IW3_RING_SECONDS, iw3_alloc_process(), &output);
	iw3_media_audio_format format;
	memset(&format, 0, sizeof format);

	if (st != DD_OK || !pcm_format_from_output(pf_audio_output_format(&output), &format))
	{
		if (output.native != 0)
		{
			pf_audio_output_close(&output);
		}
		session_lose_sound(ses, iw3_cs("No usable audio output. Check that speakers or headphones are enabled."));
		return;
	}
	if (!audio_source_convert(&ses->audio_source, &format))
	{
		pf_audio_output_close(&output);
		session_lose_sound(ses, iw3_cs("The sound cannot be converted to the audio output's format."));
		return;
	}

	sys_mutex_lock_exclusive(&ses->mutex);
	iw3_text_copy(dd_slice_of(ses->audio_output, sizeof ses->audio_output), iw3_cs(ses->output_id));
	ses->report_now = true;
	sys_mutex_unlock_exclusive(&ses->mutex);

	const uint32_t frame_bytes = iw3_media_audio_format_frame_bytes(&format);
	const int64_t rate = (int64_t)format.sample_rate;
	uint64_t generation = 0;
	int64_t base = 0;
	int64_t skip_before = 0;
	uint64_t frames_written = 0;
	iw3_array pending;
	iw3_array_init(&pending, sizeof(uint8_t));
	size_t pending_offset = 0;
	bool decoded_to_end = false;
	bool sound_queued = false;
	bool running = false;

	for (;;)
	{
		bool playing = false;
		float gain = 1.0f;

		sys_mutex_lock_exclusive(&ses->mutex);
		if (session_stopping(ses))
		{
			sys_mutex_unlock_exclusive(&ses->mutex);
			break;
		}
		pf_audio_output_set_volume(&output, ses->muted ? 0.0f : iw3_clamp_f32(ses->volume, 0.0f, 1.0f));
		gain = ses->muted ? 1.0f : gain_of(ses->volume);
		if (ses->generation != generation)
		{
			generation = ses->generation;
			skip_before = ses->target;
			base = ses->target;
			pf_audio_output_reset(&output);
			if (ses->scope != NULL)
			{
				iw3_audio_scope_reset(ses->scope);
			}
			running = false;
			iw3_array_clear(&pending);
			pending_offset = 0;
			frames_written = 0;
			decoded_to_end = false;
			sound_queued = false;
			ses->audio_ended = false;
			if (!audio_source_seek(&ses->audio_source, ses->target))
			{
				decoded_to_end = true;
				iw3_text_copy(dd_slice_of(ses->notice, sizeof ses->notice),
				              iw3_cs("Could not seek the sound to that position."));
			}
		}
		playing = ses->playing && !ses->scrubbing && ses->state != IW3_PLAYBACK_ENDED;
		sys_mutex_unlock_exclusive(&ses->mutex);

		if (pf_audio_output_lost(&output))
		{
			session_lose_sound(ses, iw3_cs("The audio output was disconnected."));
			break;
		}
		if (!playing)
		{
			if (running)
			{
				pf_audio_output_stop(&output);
				running = false;
			}
			(void)sys_event_wait(&ses->audio_wake, IW3_IDLE_WAIT_MS);
			continue;
		}

		for (int reads = 0; reads < IW3_AUDIO_READS_PER_LOOP && !decoded_to_end; ++reads)
		{
			int64_t pending_ticks = ((int64_t)((pending.count - pending_offset) / frame_bytes) * IW3_TICKS_PER_SECOND) /
			                        rate;
			if (pending_ticks >= IW3_SOUND_AHEAD_TICKS)
			{
				break;
			}
			iw3_media_audio_block block;
			iw3_media_audio_block_init(&block);
			iw3_media_read_result res = audio_source_read(&ses->audio_source, &block);
			if (res == IW3_MEDIA_READ_FAILED)
			{
				char err_buf[IW3_LINE_CAP];
				dd_string err = audio_source_error(&ses->audio_source, dd_slice_of(err_buf, sizeof err_buf));
				iw3_media_audio_block_free(&block);
				pf_audio_output_stop(&output);
				pf_audio_output_close(&output);
				iw3_array_free(&pending);
				session_lose_sound(ses, err);
				return;
			}
			if (res == IW3_MEDIA_READ_END)
			{
				iw3_media_audio_block_free(&block);
				decoded_to_end = true;
				break;
			}
			int64_t frames = (int64_t)(block.samples.count / frame_bytes);
			int64_t time = block.time;
			int64_t skip = 0;
			if (time < skip_before)
			{
				skip = ((skip_before - time) * rate) / IW3_TICKS_PER_SECOND;
				if (skip > frames)
				{
					skip = frames;
				}
			}
			if (skip >= frames)
			{
				iw3_media_audio_block_free(&block);
				continue;
			}
			time += (skip * IW3_TICKS_PER_SECOND) / rate;
			if (pending_offset > 0)
			{
				iw3_array_remove_range(&pending, 0, pending_offset);
				pending_offset = 0;
			}
			if (!sound_queued)
			{
				sound_queued = true;
				int64_t gap = time - base;
				if (gap > 0)
				{
					int64_t clamped_gap = gap < IW3_LONGEST_LEAD_IN_TICKS ? gap : IW3_LONGEST_LEAD_IN_TICKS;
					size_t silence_bytes = (size_t)((clamped_gap * rate) / IW3_TICKS_PER_SECOND) * frame_bytes;
					size_t old_count = pending.count;
					if (iw3_array_reserve(&pending, old_count + silence_bytes) == DD_OK)
					{
						memset(pending.p + old_count, 0, silence_bytes);
						pending.count = old_count + silence_bytes;
					}
				}
				else
				{
					base = time;
				}
			}
			size_t copy_bytes = (size_t)(frames - skip) * frame_bytes;
			size_t from = pending.count;
			(void)iw3_array_append(&pending, dd_view_of(block.samples.p + (size_t)skip * frame_bytes, copy_bytes));
			iw3_media_audio_block_free(&block);
			if (pending.count > from)
			{
				dd_slice_u8 slice = dd_slice_of(pending.p + from, pending.count - from);
				if (ses->scope != NULL)
				{
					iw3_audio_scope_feed(ses->scope, dd_view_of(slice.p, slice.len), format.sample_rate,
					                     format.channels, scope_sample_format(format.format), time);
				}
				if (gain != 1.0f)
				{
					amplify_samples(slice, format.format, gain);
				}
			}
		}

		if (pending_offset < pending.count)
		{
			size_t taken = pf_audio_output_write(&output, dd_view_of(pending.p + pending_offset,
			                                                         pending.count - pending_offset));
			pending_offset += taken;
			frames_written += taken / frame_bytes;
			if (pending_offset == pending.count)
			{
				iw3_array_clear(&pending);
				pending_offset = 0;
			}
		}
		else if (decoded_to_end && running)
		{
			pf_audio_output_silence(&output);
		}

		int64_t written_ticks = ((int64_t)frames_written * IW3_TICKS_PER_SECOND) / rate;
		if (!running && (written_ticks >= IW3_SOUND_PRIMED_TICKS || (decoded_to_end && pending.count == 0)))
		{
			pf_audio_output_start(&output);
			if (pf_audio_output_stopped(&output) && frames_written > 0)
			{
				pf_audio_output_close(&output);
				iw3_array_free(&pending);
				session_lose_sound(ses, iw3_cs("The audio output could not start."));
				return;
			}
			running = true;
		}

		sys_mutex_lock_exclusive(&ses->mutex);
		if (generation == ses->generation && ses->sound_clock)
		{
			if (running)
			{
				int64_t played_ticks = (int64_t)llround(pf_audio_output_time(&output) * (double)IW3_TICKS_PER_SECOND);
				clock_set(&ses->clock, base + played_ticks, true);
			}
			if (decoded_to_end && pending.count == 0)
			{
				ses->audio_ended = true;
				ses->sound_end = base + written_ticks;
			}
		}
		sys_mutex_unlock_exclusive(&ses->mutex);

		(void)pf_audio_output_wait(&output, IW3_AUDIO_WAIT_MS);
		(void)sys_event_wait(&ses->audio_wake, 0);
	}

	pf_audio_output_stop(&output);
	pf_audio_output_close(&output);
	iw3_array_free(&pending);
}

static void session_decode_video(iw3_av_session* ses, iw3_av_video_source* video)
{
	uint64_t decoded = 0;
	int64_t target = 0;
	bool scrubbing = false;
	bool has_reached = false;
	int64_t reached = 0;
	bool has_skipped = false;
	iw3_media_video_frame skipped;
	memset(&skipped, 0, sizeof skipped);
	bool feedback = false;
	int64_t prepared_second = INT64_MIN;
	ld_size caption_layout = {0};

	for (;;)
	{
		sys_mutex_lock_exclusive(&ses->mutex);
		while (!session_stopping(ses) && ses->generation == decoded && !session_wants_picture_locked(ses))
		{
			sys_mutex_unlock_exclusive(&ses->mutex);
			(void)sys_event_wait(&ses->video_wake, SYS_WAIT_INFINITE);
			sys_mutex_lock_exclusive(&ses->mutex);
		}
		if (session_stopping(ses))
		{
			sys_mutex_unlock_exclusive(&ses->mutex);
			if (has_skipped && skipped.picture != NULL)
			{
				iw3_image_release(skipped.picture);
			}
			return;
		}
		if (ses->generation != decoded)
		{
			decoded = ses->generation;
			target = ses->target;
			scrubbing = ses->scrubbing;
			prepared_second = INT64_MIN;
			sys_mutex_unlock_exclusive(&ses->mutex);

			bool walk = scrubbing && has_reached && target >= reached && (target - reached) <= IW3_SCRUB_WALK_TICKS;
			if (has_skipped && skipped.picture != NULL)
			{
				iw3_image_release(skipped.picture);
				skipped.picture = NULL;
			}
			has_skipped = false;
			feedback = scrubbing && !walk;
			if (!walk)
			{
				has_reached = false;
				if (!video_source_seek(video, target))
				{
					sys_mutex_lock_exclusive(&ses->mutex);
					iw3_text_copy(dd_slice_of(ses->notice, sizeof ses->notice),
					              iw3_cs("Could not seek to that position."));
					ses->report_now = true;
					sys_mutex_unlock_exclusive(&ses->mutex);
					continue;
				}
				sys_mutex_lock_exclusive(&ses->mutex);
				iw3_array_clear(&ses->subtitles);
				if (!ses->file_captions)
				{
					iw3_subtitle_events_reset(&ses->rendered_subtitles, NULL, (ld_size){0});
				}
				sys_mutex_unlock_exclusive(&ses->mutex);
			}
			continue;
		}

		/* Playing, frames are due by the clock, and the reader thins those already late; seeking, every frame
		   before the target is late, and only the last of them need be converted. */
		const bool on_clock = ses->playing && !ses->scrubbing && ses->target_queued && ses->presented;
		const int64_t deadline = on_clock ? clock_now(&ses->clock) : target;
		sys_mutex_unlock_exclusive(&ses->mutex);

		iw3_media_video_frame frame;
		memset(&frame, 0, sizeof frame);
		if (video->bundled != NULL)
		{
			iw3_media_video_reader_set_deadline(video->bundled, deadline, on_clock);
		}
		iw3_media_read_result res = video_source_read(video, &frame);

		iw3_array lines;
		iw3_array_init(&lines, sizeof(iw3_media_subtitle_event));
		if (video->bundled != NULL)
		{
			iw3_media_video_reader_take_subtitles(video->bundled, &lines);
			iw3_media_video_reader_publish_rendered_subtitles(video->bundled, &ses->rendered_subtitles);
		}
		if (ses->file_captions && res == IW3_MEDIA_READ_SAMPLE && frame.picture != NULL)
		{
			const ld_size size = {frame.picture->pixels.width, frame.picture->pixels.height};
			const int64_t at = frame.time > target ? frame.time : target;
			const int64_t second = at / IW3_TICKS_PER_SECOND;
			if (prepared_second != second || caption_layout.width != size.width || caption_layout.height != size.height)
			{
				iw3_subtitle_events_set_layout(&ses->rendered_subtitles, size);
				iw3_subtitle_events_prepare(&ses->rendered_subtitles, (double)at / (double)IW3_TICKS_PER_SECOND);
				prepared_second = second;
				caption_layout = size;
			}
		}

		sys_mutex_lock_exclusive(&ses->mutex);
		ses->subtitle_generation = decoded;
		if (lines.count > 0)
		{
			(void)iw3_array_append(&ses->subtitles, iw3_array_bytes(&lines));
		}
		iw3_array_free(&lines);

		if (ses->generation != decoded)
		{
			sys_mutex_unlock_exclusive(&ses->mutex);
			if (frame.picture != NULL)
			{
				iw3_image_release(frame.picture);
			}
			continue;
		}
		if (res == IW3_MEDIA_READ_FAILED)
		{
			char err_buf[IW3_LINE_CAP];
			dd_string err = video_source_error(video, dd_slice_of(err_buf, sizeof err_buf));
			if (frame.picture != NULL)
			{
				iw3_image_release(frame.picture);
			}
			if (!ses->has_sound)
			{
				sys_mutex_unlock_exclusive(&ses->mutex);
				session_post_failure(ses, err);
				if (has_skipped && skipped.picture != NULL)
				{
					iw3_image_release(skipped.picture);
				}
				return;
			}
			iw3_text_copy(dd_slice_of(ses->notice, sizeof ses->notice), err);
			iw3_text_append(dd_slice_of(ses->notice, sizeof ses->notice), iw3_cs(". Continuing with sound."));
			ses->video_ended = true;
			ses->target_queued = true;
			ses->report_now = true;
			session_wake_presenter(ses);
			sys_mutex_unlock_exclusive(&ses->mutex);
			continue;
		}
		if (res == IW3_MEDIA_READ_END)
		{
			if (frame.picture != NULL)
			{
				iw3_image_release(frame.picture);
			}
			ses->video_ended = true;
			if (!ses->target_queued && has_skipped)
			{
				iw3_media_video_frame* dst = (iw3_media_video_frame*)iw3_array_push(&ses->frames);
				if (dst != NULL)
				{
					*dst = skipped;
					skipped.picture = NULL;
				}
				else if (skipped.picture != NULL)
				{
					iw3_image_release(skipped.picture);
					skipped.picture = NULL;
				}
			}
			else if (has_skipped && skipped.picture != NULL)
			{
				iw3_image_release(skipped.picture);
				skipped.picture = NULL;
			}
			has_skipped = false;
			ses->target_queued = true;
			session_wake_presenter(ses);
			sys_mutex_unlock_exclusive(&ses->mutex);
			continue;
		}

		int64_t dur = frame.duration > 1 ? frame.duration : 1;
		reached = frame.time + dur;
		has_reached = true;
		if (reached <= target)
		{
			if (feedback)
			{
				feedback = false;
				frame.early = true;
				iw3_media_video_frame* dst = (iw3_media_video_frame*)iw3_array_push(&ses->frames);
				if (dst != NULL)
				{
					*dst = frame;
				}
				else if (frame.picture != NULL)
				{
					iw3_image_release(frame.picture);
				}
				session_wake_presenter(ses);
			}
			else
			{
				if (has_skipped && skipped.picture != NULL)
				{
					iw3_image_release(skipped.picture);
				}
				skipped = frame;
				has_skipped = true;
			}
			sys_mutex_unlock_exclusive(&ses->mutex);
			continue;
		}

		if (has_skipped && skipped.picture != NULL)
		{
			iw3_image_release(skipped.picture);
			skipped.picture = NULL;
		}
		has_skipped = false;
		ses->target_queued = true;
		iw3_media_video_frame* dst = (iw3_media_video_frame*)iw3_array_push(&ses->frames);
		if (dst != NULL)
		{
			*dst = frame;
		}
		else if (frame.picture != NULL)
		{
			iw3_image_release(frame.picture);
		}
		session_wake_presenter(ses);
		sys_mutex_unlock_exclusive(&ses->mutex);
	}
}

static void session_video_main(void* ctx)
{
	iw3_av_session* ses = (iw3_av_session*)ctx;
	sys_thread_set_name(iw3_cs("media video"));

	iw3_media_info info;
	iw3_media_info_init(&info);
	iw3_media_probe_software(ses->path, &ses->stop_cancel, ses->stop_gen, &info);
	if (session_stopping(ses))
	{
		iw3_media_info_free(&info);
		return;
	}

	iw3_array sub_files;
	iw3_array_init(&sub_files, sizeof(iw3_subtitle_offer));
	if (info.has_video)
	{
		iw3_subtitle_files_in_folder(ses->path, &ses->stop_cancel, ses->stop_gen, &sub_files);
	}

	int32_t subtitle = ses->options.subtitle;
	dd_string subtitle_file = ses->options.subtitle_file;
	if (subtitle < 0 && subtitle_file.len == 0 && ses->options.choose_subtitles)
	{
		iw3_array offers;
		iw3_array_init(&offers, sizeof(iw3_subtitle_offer));
		for (size_t i = 0; i < info.streams.count; ++i)
		{
			const iw3_media_stream_info* s = (const iw3_media_stream_info*)iw3_array_at(&info.streams, i);
			if (s->kind == IW3_MEDIA_STREAM_SUBTITLE && s->playable)
			{
				iw3_subtitle_offer* o = (iw3_subtitle_offer*)iw3_array_push(&offers);
				if (o != NULL)
				{
					memset(o, 0, sizeof *o);
					o->choice.stream = s->index;
					o->language = s->language;
					o->forced = s->forced;
				}
			}
		}
		for (size_t i = 0; i < sub_files.count; ++i)
		{
			const iw3_subtitle_offer* f = (const iw3_subtitle_offer*)iw3_array_at(&sub_files, i);
			iw3_subtitle_offer* o = (iw3_subtitle_offer*)iw3_array_push(&offers);
			if (o != NULL)
			{
				*o = *f;
			}
		}
		iw3_subtitle_choice chosen = iw3_choose_subtitles(&offers, IW3_SUBTITLE_MODE_FOREIGN, iw3_string_empty(),
		                                                  speech_language(&info, ses->options.audio));
		subtitle = chosen.stream;
		subtitle_file = chosen.sidecar;
		iw3_array_free(&offers);
	}

	iw3_av_video_source video;
	memset(&video, 0, sizeof video);
	iw3_av_audio_source audio;
	memset(&audio, 0, sizeof audio);
	int32_t video_idx = -1;
	int32_t audio_idx = -1;
	int32_t subtitle_idx = -1;

	if (info.has_video)
	{
		video.bundled = iw3_media_video_reader_create();
		if (video.bundled != NULL &&
		    !iw3_media_video_reader_open(video.bundled, ses->path, &ses->stop_cancel, ses->stop_gen, ses->options.video,
		                                 subtitle_file.len == 0 ? subtitle : -1, ses->output))
		{
			iw3_media_video_reader_destroy(video.bundled);
			video.bundled = NULL;
		}
		if (video.bundled != NULL)
		{
			video_idx = iw3_media_video_reader_stream_index(video.bundled);
			subtitle_idx = iw3_media_video_reader_subtitle_index(video.bundled);
		}
	}
	if (info.has_audio && !session_stopping(ses))
	{
		audio.bundled = iw3_media_audio_reader_create();
		if (audio.bundled != NULL && !iw3_media_audio_reader_open(audio.bundled, ses->path, &ses->stop_cancel,
		                                                          ses->stop_gen, ses->options.audio))
		{
			iw3_media_audio_reader_destroy(audio.bundled);
			audio.bundled = NULL;
		}
		if (audio.bundled != NULL)
		{
			audio_idx = iw3_media_audio_reader_stream_index(audio.bundled);
		}
	}
	if (session_stopping(ses))
	{
		video_source_destroy(&video);
		audio_source_destroy(&audio);
		iw3_array_free(&sub_files);
		iw3_media_info_free(&info);
		return;
	}

	bool can_seek = info.has_duration;
	bool has_duration = info.has_duration;
	int64_t duration = info.duration;
	bool missing_video = info.has_video && video.bundled == NULL;
	if ((video.bundled == NULL && audio.bundled == NULL) || missing_video)
	{
		iw3_media_system_decoder* sys_vid = iw3_media_system_open(ses->path, true);
		if (sys_vid != NULL && (!missing_video || iw3_media_system_decoder_has_video(sys_vid)))
		{
			can_seek = iw3_media_system_decoder_can_seek(sys_vid);
			has_duration = iw3_media_system_decoder_duration(sys_vid, &duration);
			bool sys_sound = iw3_media_system_decoder_has_audio(sys_vid) && audio.bundled == NULL;
			if (iw3_media_system_decoder_has_video(sys_vid))
			{
				video_source_destroy(&video);
				video.sys = sys_vid;
			}
			else
			{
				iw3_media_system_decoder_destroy(sys_vid);
			}
			if (sys_sound)
			{
				iw3_media_system_decoder* sys_aud = iw3_media_system_open(ses->path, false);
				if (sys_aud != NULL && iw3_media_system_decoder_has_audio(sys_aud))
				{
					audio.sys = sys_aud;
				}
				else if (sys_aud != NULL)
				{
					iw3_media_system_decoder_destroy(sys_aud);
				}
			}
			video_idx = -1;
			audio_idx = -1;
			subtitle_idx = -1;
		}
		else if (sys_vid != NULL)
		{
			iw3_media_system_decoder_destroy(sys_vid);
		}
	}

	bool has_video = (video.bundled != NULL || video.sys != NULL);
	bool has_audio = (audio.bundled != NULL || audio.sys != NULL);
	if (!has_video && !has_audio)
	{
		dd_string err = info.error[0] != '\0' ? iw3_cs(info.error) : iw3_cs("No supported track could be decoded.");
		session_post_failure(ses, err);
		iw3_array_free(&sub_files);
		iw3_media_info_free(&info);
		return;
	}

	char notice[IW3_LINE_CAP];
	notice[0] = '\0';
	if (info.has_video && !has_video)
	{
		iw3_text_copy(dd_slice_of(notice, sizeof notice),
		              iw3_cs("The video codec is unavailable; playing sound only."));
	}
	else if (info.has_audio && !has_audio)
	{
		iw3_text_copy(dd_slice_of(notice, sizeof notice),
		              iw3_cs("The audio codec is unavailable; playing video without sound."));
	}

	iw3_array file_lines;
	iw3_array_init(&file_lines, sizeof(iw3_media_subtitle_event));
	if (subtitle_file.len > 0 && has_video)
	{
		const dd_string ext = sys_path_extension(subtitle_file);
		const bool styled = iw3_text_ieq(ext, iw3_cs(".ass")) || iw3_text_ieq(ext, iw3_cs(".ssa"));
		const bool picture = iw3_text_ieq(ext, iw3_cs(".sup")) || iw3_text_ieq(ext, iw3_cs(".idx"));
		if (styled || picture)
		{
			iw3_subtitle_file file;
			iw3_decode_subtitle_file(subtitle_file, &ses->stop_cancel, ses->stop_gen, &file);
			if (file.events.count != 0)
			{
				iw3_subtitle_events_reset(&ses->rendered_subtitles, &file.script, (ld_size){0});
				iw3_subtitle_events_add_all(&ses->rendered_subtitles, &file.events);
				ses->file_captions = iw3_subtitle_events_size(&ses->rendered_subtitles) != 0;
			}
			iw3_subtitle_file_free(&file);
		}
		if (!picture)
		{
			iw3_read_subtitle_file(subtitle_file, info.frame_rate, &ses->stop_cancel, ses->stop_gen, &file_lines);
		}
		if (!ses->file_captions && file_lines.count == 0 && notice[0] == '\0')
		{
			iw3_text_copy(dd_slice_of(notice, sizeof notice), iw3_cs("The subtitle file could not be read."));
		}
	}

	bool has_start = ses->options.has_start;
	int64_t start = ses->options.start;
	if (!has_start && ses->options.resume && has_duration)
	{
		has_start = iw3_resume_positions_at(ses->path, duration, &start);
	}

	sys_mutex_lock_exclusive(&ses->mutex);
	ses->has_video = has_video;
	ses->has_sound = has_audio;
	ses->sound_clock = has_audio;
	ses->can_seek = can_seek;
	ses->has_duration = has_duration;
	ses->duration = has_duration ? duration : 0;
	iw3_text_copy(dd_slice_of(ses->notice, sizeof ses->notice), iw3_cs(notice));
	ses->file_lines = file_lines;
	ses->audio_source = audio;

	ses->stream_count = 0;
	for (size_t i = 0; i < info.streams.count && ses->stream_count < IW3_MAX_PLAYABLE_STREAMS; ++i)
	{
		const iw3_media_stream_info* s = (const iw3_media_stream_info*)iw3_array_at(&info.streams, i);
		if (!s->playable || (video_idx < 0 && audio_idx < 0))
		{
			continue;
		}
		if (s->kind == IW3_MEDIA_STREAM_SUBTITLE && video_idx < 0)
		{
			continue;
		}
		iw3_playable_stream* ps = &ses->streams[ses->stream_count++];
		memset(ps, 0, sizeof *ps);
		ps->kind = s->kind == IW3_MEDIA_STREAM_VIDEO   ? IW3_STREAM_VIDEO
		           : s->kind == IW3_MEDIA_STREAM_AUDIO ? IW3_STREAM_AUDIO
		                                               : IW3_STREAM_SUBTITLE;
		ps->index = s->index;
		iw3_text_copy(dd_slice_of(ps->name, sizeof ps->name), s->name);
		ps->selected = s->kind == IW3_MEDIA_STREAM_VIDEO   ? s->index == video_idx
		               : s->kind == IW3_MEDIA_STREAM_AUDIO ? s->index == audio_idx
		                                                   : s->index == subtitle_idx;
	}
	if (has_video)
	{
		for (size_t i = 0; i < sub_files.count && ses->stream_count < IW3_MAX_PLAYABLE_STREAMS; ++i)
		{
			const iw3_subtitle_offer* f = (const iw3_subtitle_offer*)iw3_array_at(&sub_files, i);
			iw3_playable_stream* ps = &ses->streams[ses->stream_count++];
			memset(ps, 0, sizeof *ps);
			ps->kind = IW3_STREAM_SUBTITLE;
			ps->index = IW3_SUBTITLE_FILE_INDEX + (int32_t)i;
			iw3_subtitle_file_name(f, dd_slice_of(ps->name, sizeof ps->name));
			ps->selected = (ses->file_captions || file_lines.count > 0) &&
			               paths_equal(f->choice.sidecar, subtitle_file);
			ps->file = f->choice.sidecar;
		}
	}
	iw3_array_free(&sub_files);
	iw3_media_info_free(&info);

	session_restart_locked(ses, (has_start && can_seek) ? start : 0);
	ses->state = ses->playing ? IW3_PLAYBACK_PLAYING : IW3_PLAYBACK_READY;
	ses->report_now = true;

	dd_error err = {0};
	if (has_audio)
	{
		if (sys_thread_start(&ses->audio_thread, session_audio_main, ses, &err) == DD_OK)
		{
			ses->audio_started = true;
		}
	}
	if (sys_thread_start(&ses->presenter_thread, session_presenter_main, ses, &err) == DD_OK)
	{
		ses->presenter_started = true;
	}
	bool threads_ok = ses->presenter_started && (!has_audio || ses->audio_started);
	sys_mutex_unlock_exclusive(&ses->mutex);

	if (!threads_ok)
	{
		session_post_failure(ses, iw3_cs("A media playback thread could not be started."));
		video_source_destroy(&video);
		return;
	}

	if (has_video)
	{
		session_decode_video(ses, &video);
	}
	video_source_destroy(&video);
}

static void session_release_fn(iw3_shared* s)
{
	iw3_av_session* ses = (iw3_av_session*)s;
	session_clear_frames_locked(ses);
	iw3_array_free(&ses->frames);
	iw3_array_free(&ses->subtitles);
	iw3_subtitle_events_free(&ses->rendered_subtitles);
	iw3_array_free(&ses->file_lines);
	if (ses->failure != NULL)
	{
		dd_free(iw3_alloc_process(), ses->failure, sizeof *ses->failure);
		ses->failure = NULL;
	}
	if (ses->picture != NULL)
	{
		iw3_image_release(ses->picture);
		ses->picture = NULL;
	}
	audio_source_destroy(&ses->audio_source);
	sys_event_destroy(&ses->video_wake);
	sys_event_destroy(&ses->presenter_wake);
	sys_event_destroy(&ses->audio_wake);
	if (ses->link != NULL)
	{
		iw3_shared_release(&ses->link->shared);
		ses->link = NULL;
	}
}

static iw3_av_session* session_create(dd_string path, const iw3_av_player_link* link,
                                      const iw3_av_open_options* options, float volume, bool muted, dd_string output_id,
                                      iw3_audio_scope* scope, iw3_av_host host)
{
	iw3_av_session* ses = (iw3_av_session*)iw3_shared_alloc(sizeof(iw3_av_session), IW3_SHARED_AV_SESSION,
	                                                        session_release_fn);
	if (ses == NULL)
	{
		return NULL;
	}

	ses->path = iw3_intern(path);
	ses->link = (const iw3_av_player_link*)iw3_shared_retain(&link->shared);
	ses->options = *options;
	ses->output.planar = options->planar;
	ses->output.gpu = pf_gpu_device() != NULL && !sys_guard_suppressed(SYS_GUARD_GPU_RENDER) &&
	                  !sys_guard_suppressed(SYS_GUARD_HW_VIDEO_DECODE);
	ses->options.subtitle_file = iw3_intern(options->subtitle_file);
	iw3_text_copy(dd_slice_of(ses->output_id, sizeof ses->output_id), output_id);
	ses->scope = scope;
	ses->host = host;
	ses->volume = volume;
	ses->muted = muted;
	ses->playing = options->autoplay;
	ses->state = IW3_PLAYBACK_OPENING;
	ses->video_ended = true;
	ses->audio_ended = true;

	iw3_array_init(&ses->frames, sizeof(iw3_media_video_frame));
	iw3_array_init(&ses->subtitles, sizeof(iw3_media_subtitle_event));
	iw3_subtitle_events_init(&ses->rendered_subtitles);
	iw3_array_init(&ses->file_lines, sizeof(iw3_media_subtitle_event));

	ses->failure = (iw3_av_failure_parcel*)dd_alloc(iw3_alloc_process(), sizeof *ses->failure);
	if (ses->failure == NULL)
	{
		iw3_shared_release(&ses->shared);
		return NULL;
	}
	memset(ses->failure, 0, sizeof *ses->failure);

	dd_error err = {0};
	if (sys_event_init(&ses->video_wake, false, false, &err) != DD_OK ||
	    sys_event_init(&ses->presenter_wake, false, false, &err) != DD_OK ||
	    sys_event_init(&ses->audio_wake, false, false, &err) != DD_OK)
	{
		iw3_shared_release(&ses->shared);
		return NULL;
	}

	ses->stop_gen = iw3_cancel_begin(&ses->stop_cancel);

	sys_mutex_lock_exclusive(&ses->mutex);
	if (sys_thread_start(&ses->video_thread, session_video_main, ses, &err) == DD_OK)
	{
		ses->video_started = true;
	}
	sys_mutex_unlock_exclusive(&ses->mutex);

	if (!ses->video_started)
	{
		session_post_failure(ses, iw3_cs("Media playback could not start."));
	}
	return ses;
}

static void session_stop_and_destroy(iw3_av_session* ses)
{
	if (ses == NULL)
	{
		return;
	}
	sys_atomic_store_u32(&ses->stopping, 1);
	(void)iw3_cancel_begin(&ses->stop_cancel);
	session_wake_all(ses);

	if (ses->video_started)
	{
		sys_thread_join(&ses->video_thread);
		ses->video_started = false;
	}
	if (ses->presenter_started)
	{
		sys_thread_join(&ses->presenter_thread);
		ses->presenter_started = false;
	}
	if (ses->audio_started)
	{
		sys_thread_join(&ses->audio_thread);
		ses->audio_started = false;
	}
	iw3_shared_release(&ses->shared);
}

/* ---- Player implementation ----------------------------------------------------------------------------------- */

static void player_notify(const iw3_av_player* player)
{
	if (player->on_status != NULL)
	{
		player->on_status(player->on_status_ctx, &player->status);
	}
}

static void player_present_picture(iw3_av_player* player)
{
	if (player->picture == NULL)
	{
		return;
	}
	const iw3_image* shown = NULL;
	if (player->turn == 0)
	{
		shown = iw3_image_retain(player->picture);
	}
	else
	{
		static const draw_simple_transform turns[4] = {DRAW_SIMPLE_NONE, DRAW_SIMPLE_ROT_270, DRAW_SIMPLE_ROT_180,
		                                               DRAW_SIMPLE_ROT_90};
		int32_t t = iw3_clamp_i32(player->turn, 0, 3);
		draw_simple_transform xf = turns[t];
		dd_image_view src = iw3_image_view(player->picture);
		bool swaps = draw_simple_transform_swaps(xf);
		int32_t w = swaps ? src.height : src.width;
		int32_t h = swaps ? src.width : src.height;
		iw3_image* rotated = iw3_image_create(src.format, w, h);
		if (rotated != NULL)
		{
			if (draw_surface_transform(src, xf, rotated->pixels) == DD_OK)
			{
				shown = rotated;
			}
			else
			{
				iw3_image_release(rotated);
			}
		}
	}
	if (shown == NULL)
	{
		return;
	}
	player->picture_gen += 1;
	if (player->on_picture != NULL)
	{
		player->on_picture(player->on_picture_ctx, shown, player->picture_gen);
	}
	iw3_image_release(shown);
	iw3_av_host_invalidate_view(&player->host, 0);
}

static void player_shutdown(iw3_av_player* player)
{
	if (player->link != NULL)
	{
		sys_mutex_lock_exclusive(&player->link->mutex);
		player->link->player = NULL;
		sys_mutex_unlock_exclusive(&player->link->mutex);
		iw3_shared_release(&player->link->shared);
		player->link = NULL;
	}
	if (player->session != NULL)
	{
		session_stop_and_destroy(player->session);
		player->session = NULL;
	}
	if (player->picture != NULL)
	{
		iw3_image_release(player->picture);
		player->picture = NULL;
		iw3_av_host_invalidate_view(&player->host, 0);
	}
}

static void player_remember(const iw3_av_player* player)
{
	if (player->session != NULL && player->status.can_seek && player->status.has_duration &&
	    player->status.state != IW3_PLAYBACK_ERROR && player->status.state != IW3_PLAYBACK_OPENING)
	{
		int64_t pos = player->status.state == IW3_PLAYBACK_ENDED ? player->status.duration : player->status.position;
		iw3_resume_positions_remember(player->path, pos, player->status.duration);
	}
}

static void player_fail(iw3_av_player* player, dd_string message)
{
	player_shutdown(player);
	player->status.state = IW3_PLAYBACK_ERROR;
	player->status.has_video = false;
	player->status.can_seek = false;
	iw3_text_copy(dd_slice_of(player->status.error, sizeof player->status.error), message);
	iw3_log(iw3_cs("media"), message);
	player_notify(player);
}

static void player_reported(iw3_av_player* player, const iw3_playback_status* status)
{
	player->status = *status;
	player->status.volume = player->volume;
	player->status.muted = player->muted;
	player_notify(player);
}

static void player_failed(iw3_av_player* player, dd_string error)
{
	player_fail(player, error);
}

static void player_show_picture(iw3_av_player* player)
{
	if (player->session == NULL)
	{
		return;
	}
	sys_mutex_lock_exclusive(&player->session->picture_mutex);
	const iw3_image* pic = player->session->picture != NULL ? iw3_image_retain(player->session->picture) : NULL;
	sys_mutex_unlock_exclusive(&player->session->picture_mutex);
	if (pic == NULL)
	{
		return;
	}
	if (player->picture != NULL)
	{
		iw3_image_release(player->picture);
	}
	player->picture = pic;
	player_present_picture(player);
}

static void player_reopen(iw3_av_player* player, iw3_av_open_options options)
{
	options.autoplay = player->status.state == IW3_PLAYBACK_PLAYING;
	options.has_start = true;
	options.start = iw3_av_player_now(player);
	options.resume = false;
	const iw3_image* keep = player->picture != NULL ? iw3_image_retain(player->picture) : NULL;
	iw3_av_player_open(player, player->path, &options);
	if (keep != NULL)
	{
		if (player->picture != NULL)
		{
			iw3_image_release(player->picture);
		}
		player->picture = keep;
	}
}

iw3_av_player* iw3_av_player_create(iw3_av_host host, iw3_av_status_fn on_status, void* on_status_ctx)
{
	iw3_av_player* player = (iw3_av_player*)dd_alloc(iw3_alloc_process(), sizeof(iw3_av_player));
	if (player == NULL)
	{
		return NULL;
	}
	memset(player, 0, sizeof *player);
	player->host = host;
	player->on_status = on_status;
	player->on_status_ctx = on_status_ctx;
	player->playback_options = iw3_playback_options_default();
	player->volume = 1.0f;
	player->status.volume = 1.0f;
	player->scope = (iw3_audio_scope*)dd_alloc(iw3_alloc_process(), sizeof(iw3_audio_scope));
	if (player->scope != NULL)
	{
		iw3_audio_scope_init(player->scope);
	}
	return player;
}

void iw3_av_player_destroy(iw3_av_player* player)
{
	if (player == NULL)
	{
		return;
	}
	player->on_status = NULL;
	player->on_picture = NULL;
	iw3_av_player_close(player);
	if (player->scope != NULL)
	{
		iw3_audio_scope_free(player->scope);
		dd_free(iw3_alloc_process(), player->scope, sizeof(iw3_audio_scope));
		player->scope = NULL;
	}
	dd_free(iw3_alloc_process(), player, sizeof(iw3_av_player));
}

void iw3_av_player_open(iw3_av_player* player, dd_string path, const iw3_av_open_options* options)
{
	if (player == NULL)
	{
		return;
	}
	iw3_av_open_options opt = options != NULL ? *options : iw3_av_open_options_default(true);
	iw3_av_player_close(player);
	++player->session_version;
	player->path = iw3_intern(path);
	player->options = opt;
	memset(&player->status, 0, sizeof player->status);
	player->status.volume = player->volume;
	player->status.muted = player->muted;
	player->status.state = IW3_PLAYBACK_OPENING;
	player_notify(player);

	sys_path_state st;
	memset(&st, 0, sizeof st);
	dd_error err = {0};
	if (sys_path_state_get(player->path, &st, &err) != DD_OK || st.presence != SYS_PRESENCE_FOUND ||
	    (st.flags & SYS_STATE_DIRECTORY) != 0)
	{
		player_fail(player, iw3_cs("The media file is not available."));
		return;
	}

	iw3_av_player_link* link = (iw3_av_player_link*)iw3_shared_alloc(sizeof(iw3_av_player_link), IW3_SHARED_PLAYER_LINK,
	                                                                 NULL);
	if (link == NULL)
	{
		player_fail(player, iw3_cs("Media playback could not start."));
		return;
	}
	link->player = player;
	player->link = link;
	player->session = session_create(player->path, link, &opt, player->volume, player->muted, iw3_cs(player->output_id),
	                                 player->scope, player->host);
	if (player->session == NULL)
	{
		player_fail(player, iw3_cs("Media playback could not start."));
	}
}

void iw3_av_player_play(iw3_av_player* player)
{
	if (player == NULL)
	{
		return;
	}
	if (player->status.state == IW3_PLAYBACK_STOPPED && player->session == NULL)
	{
		iw3_av_player_open(player, player->path, &player->options);
		return;
	}
	if (player->session != NULL &&
	    (iw3_av_can_play(player->status.state) || player->status.state == IW3_PLAYBACK_OPENING))
	{
		iw3_av_session* ses = player->session;
		sys_mutex_lock_exclusive(&ses->mutex);
		if (ses->state == IW3_PLAYBACK_ENDED)
		{
			session_restart_locked(ses, 0);
		}
		ses->playing = true;
		ses->state = IW3_PLAYBACK_PLAYING;
		if (!ses->sound_clock && (ses->presented || !ses->has_video))
		{
			clock_run(&ses->clock, true);
		}
		ses->report_now = true;
		session_wake_all(ses);
		sys_mutex_unlock_exclusive(&ses->mutex);
	}
}

void iw3_av_player_pause(iw3_av_player* player)
{
	if (player == NULL || player->session == NULL)
	{
		return;
	}
	if (player->status.state == IW3_PLAYBACK_PLAYING || player->status.state == IW3_PLAYBACK_OPENING)
	{
		iw3_av_session* ses = player->session;
		sys_mutex_lock_exclusive(&ses->mutex);
		if (ses->playing)
		{
			ses->playing = false;
			ses->state = IW3_PLAYBACK_PAUSED;
			clock_run(&ses->clock, false);
			ses->report_now = true;
			session_wake_all(ses);
		}
		sys_mutex_unlock_exclusive(&ses->mutex);
	}
}

void iw3_av_player_stop(iw3_av_player* player)
{
	if (player == NULL)
	{
		return;
	}
	if (player->status.state == IW3_PLAYBACK_OPENING)
	{
		iw3_av_player_close(player);
		player->status.state = IW3_PLAYBACK_STOPPED;
		player_notify(player);
		return;
	}
	if (player->session != NULL && player->status.state != IW3_PLAYBACK_STOPPED)
	{
		iw3_av_session* ses = player->session;
		sys_mutex_lock_exclusive(&ses->mutex);
		ses->playing = false;
		session_restart_locked(ses, 0);
		ses->state = IW3_PLAYBACK_STOPPED;
		ses->report_now = true;
		session_wake_all(ses);
		sys_mutex_unlock_exclusive(&ses->mutex);
	}
}

void iw3_av_player_seek(iw3_av_player* player, int64_t ticks, bool scrubbing)
{
	if (player == NULL || player->session == NULL || !player->status.can_seek ||
	    player->status.state == IW3_PLAYBACK_OPENING || player->status.state == IW3_PLAYBACK_ERROR)
	{
		return;
	}
	int64_t target = ticks < 0 ? 0 : ticks;
	if (player->status.has_duration && target > player->status.duration)
	{
		target = player->status.duration;
	}
	player->status.position = target;
	player->status.scrubbing = scrubbing;

	iw3_av_session* ses = player->session;
	sys_mutex_lock_exclusive(&ses->mutex);
	if (ses->can_seek)
	{
		int64_t clamped = target;
		if (ses->has_duration && clamped > ses->duration)
		{
			clamped = ses->duration;
		}
		session_restart_locked(ses, clamped);
		ses->scrubbing = scrubbing;
		if (ses->state == IW3_PLAYBACK_ENDED)
		{
			ses->state = IW3_PLAYBACK_PAUSED;
		}
		ses->report_now = true;
		session_wake_all(ses);
	}
	sys_mutex_unlock_exclusive(&ses->mutex);
}

void iw3_av_player_volume(iw3_av_player* player, float value)
{
	if (player == NULL || !isfinite(value))
	{
		return;
	}
	player->volume = iw3_clamp_f32(value, 0.0f, IW3_LOUDEST_VOLUME);
	player->status.volume = player->volume;
	if (player->session != NULL)
	{
		iw3_av_session* ses = player->session;
		sys_mutex_lock_exclusive(&ses->mutex);
		ses->volume = player->volume;
		ses->muted = player->muted;
		session_wake_sound(ses);
		sys_mutex_unlock_exclusive(&ses->mutex);
	}
	player_notify(player);
}

void iw3_av_player_mute(iw3_av_player* player, bool muted)
{
	if (player == NULL)
	{
		return;
	}
	player->muted = muted;
	player->status.muted = muted;
	if (player->session != NULL)
	{
		iw3_av_session* ses = player->session;
		sys_mutex_lock_exclusive(&ses->mutex);
		ses->volume = player->volume;
		ses->muted = player->muted;
		session_wake_sound(ses);
		sys_mutex_unlock_exclusive(&ses->mutex);
	}
	player_notify(player);
}

void iw3_av_player_audio_output(iw3_av_player* player, dd_string id)
{
	if (player == NULL)
	{
		return;
	}
	dd_string cur = iw3_cs(player->output_id);
	if (cur.len == id.len && (id.len == 0 || memcmp(cur.p, id.p, id.len) == 0))
	{
		return;
	}
	iw3_text_copy(dd_slice_of(player->output_id, sizeof player->output_id), id);
	if (player->session == NULL || player->status.state == IW3_PLAYBACK_ERROR)
	{
		return;
	}
	if (player->status.state == IW3_PLAYBACK_OPENING)
	{
		iw3_av_player_open(player, player->path, &player->options);
	}
	else if (player->status.has_audio)
	{
		player_reopen(player, player->options);
	}
}

void iw3_av_player_turn(iw3_av_player* player, int32_t clockwise_quarter_turns)
{
	if (player == NULL)
	{
		return;
	}
	player->turn = clockwise_quarter_turns;
	player_present_picture(player);
}

void iw3_av_player_select_stream(iw3_av_player* player, iw3_stream_kind kind, int32_t index)
{
	if (player == NULL || player->session == NULL || player->status.state == IW3_PLAYBACK_OPENING ||
	    player->status.state == IW3_PLAYBACK_ERROR)
	{
		return;
	}
	iw3_av_open_options opt = player->options;
	opt.choose_subtitles = false;
	if (kind != IW3_STREAM_SUBTITLE)
	{
		opt.subtitle = -1;
		opt.subtitle_file = iw3_string_empty();
	}
	for (size_t i = 0; i < player->status.stream_count; ++i)
	{
		const iw3_playable_stream* s = &player->status.streams[i];
		if (!s->selected || s->kind == kind)
		{
			continue;
		}
		switch (s->kind)
		{
		case IW3_STREAM_VIDEO: opt.video = s->index; break;
		case IW3_STREAM_AUDIO: opt.audio = s->index; break;
		case IW3_STREAM_SUBTITLE:
			if (s->file.len > 0)
			{
				opt.subtitle_file = s->file;
			}
			else
			{
				opt.subtitle = s->index;
			}
			break;
		}
	}
	switch (kind)
	{
	case IW3_STREAM_VIDEO: opt.video = index; break;
	case IW3_STREAM_AUDIO: opt.audio = index; break;
	case IW3_STREAM_SUBTITLE:
	{
		dd_string chosen_file = iw3_string_empty();
		for (size_t i = 0; i < player->status.stream_count; ++i)
		{
			const iw3_playable_stream* s = &player->status.streams[i];
			if (s->kind == IW3_STREAM_SUBTITLE && s->index == index)
			{
				chosen_file = s->file;
				break;
			}
		}
		opt.subtitle_file = chosen_file;
		opt.subtitle = chosen_file.len == 0 ? index : -1;
		break;
	}
	}
	player_reopen(player, opt);
}

void iw3_av_player_close(iw3_av_player* player)
{
	if (player == NULL)
	{
		return;
	}
	player_remember(player);
	player_shutdown(player);
	player->status.state = IW3_PLAYBACK_CLOSED;
	player->status.position = 0;
	player->status.can_seek = false;
	player->status.has_video = false;
}

const iw3_playback_status* iw3_av_player_status(const iw3_av_player* player)
{
	return player != NULL ? &player->status : NULL;
}

const iw3_image* iw3_av_player_picture(const iw3_av_player* player, uint32_t* out_gen)
{
	if (out_gen != NULL)
	{
		*out_gen = player != NULL ? player->picture_gen : 0;
	}
	if (player == NULL || player->picture == NULL)
	{
		return NULL;
	}
	return iw3_image_retain(player->picture);
}

void iw3_av_player_set_picture_handler(iw3_av_player* player, iw3_av_picture_fn on_picture, void* ctx)
{
	if (player == NULL)
	{
		return;
	}
	player->on_picture = on_picture;
	player->on_picture_ctx = ctx;
}

dd_string iw3_av_player_subtitle(const iw3_av_player* player, dd_slice_u8 out)
{
	if (out.len == 0)
	{
		return iw3_string_empty();
	}
	out.p[0] = '\0';
	if (player == NULL || player->session == NULL)
	{
		return iw3_string_empty();
	}
	iw3_av_session* ses = player->session;
	dd_string res = iw3_string_empty();
	sys_mutex_lock_shared(&ses->mutex);
	const int64_t now = ses->scrubbing ? ses->target : clock_now(&ses->clock);
	for (size_t i = 0; ses->subtitle_generation == ses->generation && i < ses->subtitles.count; ++i)
	{
		const iw3_media_subtitle_event* ev = (const iw3_media_subtitle_event*)iw3_array_at(&ses->subtitles, i);
		if (ev->start <= now && now < ev->end)
		{
			if (res.len > 0)
			{
				res = iw3_text_append(out, iw3_cs("\n"));
			}
			res = iw3_text_append(out, ev->text);
		}
	}
	for (size_t i = 0; i < ses->file_lines.count; ++i)
	{
		const iw3_media_subtitle_event* ev = (const iw3_media_subtitle_event*)iw3_array_at(&ses->file_lines, i);
		if (ev->start > now)
		{
			break;
		}
		if (now < ev->end)
		{
			if (res.len > 0)
			{
				res = iw3_text_append(out, iw3_cs("\n"));
			}
			res = iw3_text_append(out, ev->text);
		}
	}
	sys_mutex_unlock_shared(&ses->mutex);
	return res;
}

uint64_t iw3_av_player_bitmap_subtitles(const iw3_av_player* player, uint64_t previous, iw3_array* shown,
                                        ld_size* video)
{
	iw3_av_session* ses = player != NULL ? player->session : NULL;
	if (ses == NULL)
	{
		return 0;
	}
	uint64_t key = 0;
	sys_mutex_lock_shared(&ses->mutex);
	if (ses->subtitle_generation == ses->generation)
	{
		const int64_t ticks = ses->scrubbing ? ses->target : clock_now(&ses->clock);
		const double pos = (double)ticks / (double)IW3_TICKS_PER_SECOND;
		const uint64_t active = iw3_subtitle_events_shown_key(&ses->rendered_subtitles, pos, 0, false);
		if (active != 0)
		{
			key = iw3_hash_combine(iw3_hash_combine(player->session_version, active), (uint32_t)player->turn);
			if (key != previous)
			{
				iw3_subtitle_events_at(&ses->rendered_subtitles, pos, 0, false, shown);
				*video = iw3_subtitle_events_layout(&ses->rendered_subtitles);
			}
		}
	}
	sys_mutex_unlock_shared(&ses->mutex);
	return key;
}

dd_string iw3_av_player_path(const iw3_av_player* player)
{
	return player != NULL ? player->path : iw3_string_empty();
}

int64_t iw3_av_player_now(const iw3_av_player* player)
{
	if (player == NULL)
	{
		return 0;
	}
	if (player->session != NULL)
	{
		return clock_now(&player->session->clock);
	}
	return player->status.position;
}

iw3_av_visualizer* iw3_av_player_scope(iw3_av_player* player)
{
	return (player != NULL && player->scope != NULL) ? &player->scope->spectrum : NULL;
}

iw3_playback_options iw3_av_player_playback_options(const iw3_av_player* player)
{
	if (player == NULL)
	{
		return iw3_playback_options_default();
	}
	iw3_playback_options out = player->playback_options;
	out.volume = iw3_clamp_i32((int32_t)lroundf(player->volume * 100.0f), 0, 200);
	out.muted = player->muted;
	iw3_text_copy(dd_slice_of(out.audio_output, sizeof out.audio_output), iw3_cs(player->output_id));
	return out;
}

void iw3_av_player_set_playback_options(iw3_av_player* player, const iw3_playback_options* options)
{
	if (player == NULL || options == NULL)
	{
		return;
	}
	player->playback_options = *options;
	player->playback_options.volume = iw3_clamp_i32(options->volume, 0, 200);
	iw3_av_player_volume(player, (float)player->playback_options.volume / 100.0f);
	iw3_av_player_mute(player, options->muted);
	iw3_av_player_audio_output(player, iw3_cs(options->audio_output));
}

bool iw3_av_session_is_playing(const iw3_av_session* ses)
{
	if (ses == NULL)
	{
		return false;
	}
	sys_mutex_lock_exclusive((sys_mutex*)(uintptr_t)&ses->mutex);
	const bool playing = ses->playing;
	sys_mutex_unlock_exclusive((sys_mutex*)(uintptr_t)&ses->mutex);
	return playing;
}

double iw3_av_session_pos(const iw3_av_session* ses, double time_now)
{
	(void)time_now;
	if (ses == NULL)
	{
		return 0.0;
	}
	sys_mutex_lock_exclusive((sys_mutex*)(uintptr_t)&ses->mutex);
	const int64_t ticks = ses->scrubbing ? ses->target : clock_now(&ses->clock);
	sys_mutex_unlock_exclusive((sys_mutex*)(uintptr_t)&ses->mutex);
	return (double)ticks / (double)IW3_TICKS_PER_SECOND;
}

bool iw3_av_player_visualizer_step(iw3_av_player* player, double now, iw3_av_visualizer_frame* frame)
{
	return player != NULL && iw3_av_session_visualizer_step(player->session, now, frame);
}

bool iw3_av_session_visualizer_step(iw3_av_session* ses, double time_now, iw3_av_visualizer_frame* out_frame)
{
	(void)time_now;
	if (ses == NULL || ses->scope == NULL)
	{
		return false;
	}
	sys_mutex_lock_exclusive(&ses->mutex);
	const int64_t ticks = ses->scrubbing ? ses->target : clock_now(&ses->clock);
	sys_mutex_unlock_exclusive(&ses->mutex);

	const bool active = iw3_audio_scope_step(ses->scope, ticks, 0.0);
	if (out_frame != NULL)
	{
		sys_mutex_lock_shared(&ses->scope->mutex);
		*out_frame = ses->scope->spectrum.current;
		sys_mutex_unlock_shared(&ses->scope->mutex);
	}
	return active;
}

bool iw3_av_session_update_for_present(iw3_av_session* ses, double time_now)
{
	(void)time_now;
	if (ses == NULL)
	{
		return false;
	}

	bool updated = false;
	sys_mutex_lock_exclusive(&ses->mutex);
	const bool playing = ses->playing && !ses->scrubbing && ses->state == IW3_PLAYBACK_PLAYING;
	const int64_t ticks = ses->scrubbing ? ses->target : clock_now(&ses->clock);
	sys_mutex_unlock_exclusive(&ses->mutex);

	if (playing && ses->scope != NULL)
	{
		if (iw3_audio_scope_step(ses->scope, ticks, 0.0))
		{
			updated = true;
		}
	}

	sys_mutex_lock_exclusive(&ses->picture_mutex);
	if (ses->picture != NULL && ses->picture_gen != ses->presented_gen)
	{
		ses->presented_gen = ses->picture_gen;
		updated = true;
	}
	sys_mutex_unlock_exclusive(&ses->picture_mutex);

	return updated;
}

void iw3_av_session_mark_presented(iw3_av_session* ses, double time_now)
{
	(void)time_now;
	if (ses == NULL)
	{
		return;
	}
	sys_mutex_lock_exclusive(&ses->mutex);
	ses->last_frame_time = ses->scrubbing ? ses->target : clock_now(&ses->clock);
	sys_mutex_unlock_exclusive(&ses->mutex);
}

static uint64_t hash_subtitle_event(uint64_t key, const iw3_media_subtitle_event* ev)
{
	uint64_t h = iw3_hash_bytes(dd_view_of(&ev->start, sizeof ev->start));
	h = iw3_hash_combine(h, iw3_hash_bytes(dd_view_of(&ev->end, sizeof ev->end)));
	if (ev->text.len > 0)
	{
		h = iw3_hash_combine(h, iw3_hash_string(ev->text));
	}
	return key == 0 ? h : iw3_hash_combine(key, h);
}

uint64_t iw3_av_session_subtitles_key(const iw3_av_session* ses, double time_now)
{
	(void)time_now;
	if (ses == NULL)
	{
		return 0;
	}

	uint64_t key = 0;
	sys_mutex_lock_shared((sys_mutex*)(uintptr_t)&ses->mutex);
	const int64_t now = ses->scrubbing ? ses->target : clock_now(&ses->clock);
	for (size_t i = 0; i < ses->subtitles.count; ++i)
	{
		const iw3_media_subtitle_event* ev = (const iw3_media_subtitle_event*)iw3_array_at(&ses->subtitles, i);
		if (ev->start <= now && now < ev->end)
		{
			key = hash_subtitle_event(key, ev);
		}
	}
	for (size_t i = 0; i < ses->file_lines.count; ++i)
	{
		const iw3_media_subtitle_event* ev = (const iw3_media_subtitle_event*)iw3_array_at(&ses->file_lines, i);
		if (ev->start > now)
		{
			break;
		}
		if (now < ev->end)
		{
			key = hash_subtitle_event(key, ev);
		}
	}
	sys_mutex_unlock_shared((sys_mutex*)(uintptr_t)&ses->mutex);
	return key;
}

static void release_video_picture(const void* owner)
{
	iw3_image_release(owner);
}

dd_status iw3_av_set_video_texture(draw_textures* textures, const iw3_image* picture, draw_texture_ref* ref)
{
	(void)iw3_image_retain(picture);
	if (picture != NULL && picture->video != NULL &&
	    pf_video_surface_set_frame(textures, picture->video, picture->pixels.width, picture->pixels.height, picture,
	                               release_video_picture, ref) == DD_OK)
	{
		return DD_OK;
	}
	const dd_status status = draw_textures_set_frame(textures, iw3_image_view(picture), picture, release_video_picture,
	                                                 ref);
	if (status != DD_OK)
	{
		iw3_image_release(picture);
	}
	return status;
}

bool iw3_av_session_update_texture(iw3_av_session* ses, draw_textures* textures, draw_texture_ref* tex_ref,
                                   bool* out_invalid)
{
	if (out_invalid != NULL)
	{
		*out_invalid = false;
	}
	if (ses == NULL || textures == NULL || tex_ref == NULL)
	{
		return false;
	}

	sys_mutex_lock_exclusive(&ses->picture_mutex);
	const iw3_image* pic = ses->picture != NULL ? iw3_image_retain(ses->picture) : NULL;
	const uint32_t gen = ses->picture_gen;
	const uint32_t last_gen = ses->texture_gen;
	const draw_texture_ref last_ref = ses->last_texture_ref;
	sys_mutex_unlock_exclusive(&ses->picture_mutex);

	if (pic == NULL)
	{
		return false;
	}

	bool updated = false;
	const bool exists = draw_textures_info(textures, *tex_ref) != NULL;
	const bool needs_upload = !exists || gen != last_gen || last_ref.index != tex_ref->index ||
	                          last_ref.generation != tex_ref->generation;

	if (needs_upload)
	{
		const uint32_t previous = tex_ref->generation;
		const dd_status status = iw3_av_set_video_texture(textures, pic, tex_ref);
		if (status != DD_OK)
		{
			iw3_log(iw3_cs("video texture"), dd_status_name(status));
		}
		else
		{
			sys_mutex_lock_exclusive(&ses->mutex);
			ses->last_frame_time = ses->scrubbing ? ses->target : clock_now(&ses->clock);
			sys_mutex_unlock_exclusive(&ses->mutex);

			sys_mutex_lock_exclusive(&ses->picture_mutex);
			ses->texture_gen = gen;
			ses->last_texture_ref = *tex_ref;
			sys_mutex_unlock_exclusive(&ses->picture_mutex);

			if (out_invalid != NULL)
			{
				*out_invalid = !exists || previous != tex_ref->generation;
			}
			updated = true;
		}
	}

	iw3_image_release(pic);
	return updated;
}
