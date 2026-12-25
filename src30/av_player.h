// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: The media player, after Diffractor's: each stream of the file decoded on a worker thread of its own -
// the pictures into a short queue, the sound into the audio output chosen - the sound's clock the one the
// pictures keep to, and each picture shown at its time on a third; seeks found exactly, or as fast as frames
// come while a scrubber drags; the subtitles of one of the file's streams or of a file beside it; the position
// kept to resume from. Frames are handed to the UI as iw3_image with a presentation generation.

#ifndef IW3_AV_PLAYER_H
#define IW3_AV_PLAYER_H

#include "av_format.h"
#include "av_host.h"
#include "av_sound.h"
#include "av_visualizer.h"
#include "iw3_base.h"
#include "libdesktop/draw/textures.h"

#include <math.h>

#ifdef __cplusplus
extern "C"
{
#endif

enum
{
	IW3_SUBTITLE_FILE_INDEX = 0x10000,
	IW3_MAX_PLAYABLE_STREAMS = 64,
	IW3_RESUME_POSITIONS_MAX = 100
};

/* Diffractor's loudest volume, 200%: the output at its full volume, and the sound made louder still in its
   samples, by up to eight times as Diffractor's is, which lifts a quiet film well above a loud one; a sample
   that would go past full scale is held there. */
static const float IW3_LOUDEST_VOLUME = 2.0f;

typedef enum iw3_playback_state
{
	IW3_PLAYBACK_CLOSED = 0,
	IW3_PLAYBACK_OPENING,
	IW3_PLAYBACK_READY,
	IW3_PLAYBACK_PLAYING,
	IW3_PLAYBACK_PAUSED,
	IW3_PLAYBACK_STOPPED,
	IW3_PLAYBACK_ENDED,
	IW3_PLAYBACK_ERROR
} iw3_playback_state;

typedef enum iw3_stream_kind
{
	IW3_STREAM_VIDEO = 0,
	IW3_STREAM_AUDIO,
	IW3_STREAM_SUBTITLE
} iw3_stream_kind;

/* One of the streams the file plays, and whether it plays now. A subtitle file beside a video is offered as
   a subtitle stream numbered from IW3_SUBTITLE_FILE_INDEX, past any number a container gives its own. */
/* A playing file's session: opaque, retained and released through the player. */
typedef struct iw3_av_session iw3_av_session;

typedef struct iw3_playable_stream
{
	iw3_stream_kind kind;
	int32_t index;
	char name[IW3_LINE_CAP];
	bool selected;
	dd_string file; /* interned; empty for container streams */
} iw3_playable_stream;

typedef struct iw3_playback_status
{
	iw3_playback_state state;
	int64_t position;
	int64_t duration;
	float volume;
	bool muted;
	bool has_duration;
	bool can_seek;
	bool has_video;
	bool has_audio;
	bool scrubbing;
	char error[IW3_LINE_CAP];
	char notice[IW3_LINE_CAP];
	iw3_playable_stream streams[IW3_MAX_PLAYABLE_STREAMS];
	size_t stream_count;
	char audio_output[128];
} iw3_playback_status;

static inline bool iw3_av_can_play(iw3_playback_state state)
{
	return state == IW3_PLAYBACK_READY || state == IW3_PLAYBACK_PAUSED || state == IW3_PLAYBACK_STOPPED ||
	       state == IW3_PLAYBACK_ENDED;
}

static inline int64_t iw3_av_seek_position(int32_t fraction, int64_t duration)
{
	if (fraction <= 0 || duration <= 0)
	{
		return 0;
	}
	if (fraction >= 1000)
	{
		return duration;
	}
	/* Split before multiplying so even malformed near-INT64_MAX durations are safe. */
	return (duration / 1000) * fraction + (duration % 1000) * fraction / 1000;
}

/* Diffractor's rule: resume only media longer than ten seconds, only when the position saved is more than two
   seconds from the start and five from the end - neither barely begun nor as good as finished. */
static inline bool iw3_should_resume_at(int64_t duration, int64_t saved)
{
	return duration > (int64_t)10 * IW3_TICKS_PER_SECOND && saved > (int64_t)2 * IW3_TICKS_PER_SECOND &&
	       saved < duration - (int64_t)5 * IW3_TICKS_PER_SECOND;
}

static inline iw3_media_advance_kind iw3_av_advance(const iw3_sequence_end* end)
{
	if (end == NULL)
	{
		return IW3_ADVANCE_NONE;
	}
	if (end->slideshow && !end->photo && !end->playable)
	{
		return IW3_ADVANCE_STOP;
	}
	if (!(end->photo ? end->photo_elapsed : end->media_ended))
	{
		return IW3_ADVANCE_NONE;
	}
	if (!end->can_next)
	{
		return IW3_ADVANCE_STOP;
	}
	if (end->repeat == IW3_REPEAT_ONE)
	{
		return IW3_ADVANCE_HOLD;
	}
	if (!end->slideshow && !end->auto_advance)
	{
		return IW3_ADVANCE_STOP;
	}
	if (end->has_next)
	{
		return end->next_is_current ? IW3_ADVANCE_HOLD : IW3_ADVANCE_NEXT;
	}
	if (end->repeat == IW3_REPEAT_ALL && end->has_wrapped)
	{
		return end->wrapped_is_current ? IW3_ADVANCE_HOLD : IW3_ADVANCE_NEXT;
	}
	return IW3_ADVANCE_STOP;
}

/* ---- Resume positions ---------------------------------------------------------------------------------------- */

/* Remembers where path stopped for this run (up to IW3_RESUME_POSITIONS_MAX). Any thread. */
void iw3_resume_positions_remember(dd_string path, int64_t position, int64_t duration);

/* Returns true and writes *out_position if path has a resumable position for duration. Any thread. */
bool iw3_resume_positions_at(dd_string path, int64_t duration, int64_t* out_position);

/* Forgets any saved position for path. Any thread. */
void iw3_resume_positions_forget(dd_string path);

/* Number of remembered positions. Any thread. */
size_t iw3_resume_positions_size(void);

/* Clears all remembered positions (for tests). Any thread. */
void iw3_resume_positions_reset(void);

/* ---- Open options & player ----------------------------------------------------------------------------------- */

typedef struct iw3_av_open_options
{
	bool autoplay;
	bool has_start;
	int64_t start;
	bool resume;
	int32_t video;    /* -1: default */
	int32_t audio;    /* -1: default */
	int32_t subtitle; /* -1: none */
	dd_string subtitle_file;
	bool choose_subtitles;
	bool planar; /* for display only: Edit's quarter turns need packed pixels */
} iw3_av_open_options;

static inline iw3_av_open_options iw3_av_open_options_default(bool autoplay)
{
	iw3_av_open_options opt;
	memset(&opt, 0, sizeof opt);
	opt.autoplay = autoplay;
	opt.video = -1;
	opt.audio = -1;
	opt.subtitle = -1;
	return opt;
}

typedef struct iw3_av_player iw3_av_player;
struct iw3_av_visualizer;

typedef void (*iw3_av_status_fn)(void* ctx, const iw3_playback_status* status);
typedef void (*iw3_av_picture_fn)(void* ctx, const iw3_image* picture, uint32_t generation);

/* Creates a media player. Status changes reach on_status on the UI thread via host.
   Caller owns the returned player and must free it with iw3_av_player_destroy. UI thread. */
iw3_av_player* iw3_av_player_create(iw3_av_host host, iw3_av_status_fn on_status, void* on_status_ctx);

/* Stops all worker threads, joins them, saves resume position, and frees player. UI thread. */
void iw3_av_player_destroy(iw3_av_player* player);

/* Opens path with options (NULL uses autoplay=true defaults). UI thread. */
void iw3_av_player_open(iw3_av_player* player, dd_string path, const iw3_av_open_options* options);

void iw3_av_player_play(iw3_av_player* player);
void iw3_av_player_pause(iw3_av_player* player);
void iw3_av_player_stop(iw3_av_player* player);
void iw3_av_player_seek(iw3_av_player* player, int64_t ticks, bool scrubbing);

/* From 0.0f (silent) to IW3_LOUDEST_VOLUME (2.0f). UI thread. */
void iw3_av_player_volume(iw3_av_player* player, float value);
void iw3_av_player_mute(iw3_av_player* player, bool muted);

/* Audio output device id from pf_audio_devices, or empty for system default. UI thread. */
void iw3_av_player_audio_output(iw3_av_player* player, dd_string id);

/* Clockwise quarter turns (0..3) applied to presented pictures. UI thread. */
void iw3_av_player_turn(iw3_av_player* player, int32_t clockwise_quarter_turns);

/* Switches to another stream from the current position; subtitle index -1 shows none,
   and >= IW3_SUBTITLE_FILE_INDEX selects a sidecar file. UI thread. */
void iw3_av_player_select_stream(iw3_av_player* player, iw3_stream_kind kind, int32_t index);

void iw3_av_player_close(iw3_av_player* player);

const iw3_playback_status* iw3_av_player_status(const iw3_av_player* player);

/* Returns a retained iw3_image* for the current frame (or NULL) and writes its generation to *out_gen (may be NULL).
   Caller must release with iw3_image_release. UI thread. */
const iw3_image* iw3_av_player_picture(const iw3_av_player* player, uint32_t* out_gen);

void iw3_av_player_set_picture_handler(iw3_av_player* player, iw3_av_picture_fn on_picture, void* ctx);

/* Writes the subtitle currently on show (or empty) into out and returns a view of it. Any thread. */
dd_string iw3_av_player_subtitle(const iw3_av_player* player, dd_slice_u8 out);
/* Returns the active bitmap cue key, copying retained events into empty shown only when it changes. UI thread. */
uint64_t iw3_av_player_bitmap_subtitles(const iw3_av_player* player, uint64_t previous, iw3_array* shown,
                                        ld_size* video);

/* Current opened path (interned). UI thread. */
dd_string iw3_av_player_path(const iw3_av_player* player);

/* Finer playback clock in 100ns ticks. Any thread. */
int64_t iw3_av_player_now(const iw3_av_player* player);

/* Audio visualizer fed as sound plays. Valid for the lifetime of player. */
struct iw3_av_visualizer* iw3_av_player_scope(iw3_av_player* player);
bool iw3_av_player_visualizer_step(iw3_av_player* player, double now, iw3_av_visualizer_frame* frame);

iw3_playback_options iw3_av_player_playback_options(const iw3_av_player* player);
void iw3_av_player_set_playback_options(iw3_av_player* player, const iw3_playback_options* options);

bool iw3_av_session_visualizer_step(iw3_av_session* ses, double time_now, iw3_av_visualizer_frame* out_frame);
bool iw3_av_session_is_playing(const iw3_av_session* ses);
double iw3_av_session_pos(const iw3_av_session* ses, double time_now);
bool iw3_av_session_update_for_present(iw3_av_session* ses, double time_now);
void iw3_av_session_mark_presented(iw3_av_session* ses, double time_now);
uint64_t iw3_av_session_subtitles_key(const iw3_av_session* ses, double time_now);
dd_status iw3_av_set_video_texture(draw_textures* textures, const iw3_image* picture, draw_texture_ref* ref);
bool iw3_av_session_update_texture(iw3_av_session* ses, draw_textures* textures, draw_texture_ref* tex_ref,
                                   bool* out_invalid);

#ifdef __cplusplus
}
#endif

#endif
