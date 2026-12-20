// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: SID tunes as audio the player plays like any other file, and retro file classification / shown-tune
// coordination. lib64's render emulates a tune, keeps each frame's SID registers beside its samples for the
// SID monitor, and finds how long a tune lasts by running it apart (lib64/sid_render.h); here the samples
// reach FFmpeg as a WAV stream, so the session's clock, pause, seeking and end need nothing of their own.

#ifndef IW3_AV_SID_H
#define IW3_AV_SID_H

#include "av_pcm.h"
#include "av_tracker.h"
#include "files.h"
#include "lib64/sid_render.h"

#ifdef __cplusplus
extern "C"
{
#endif

enum
{
	IW3_SHARED_SID_RENDER = IW3_SHARED_FIRST_MODULE + 0
};

/* Refcounted wrapper around lib64's c64_sid_render and its sys_mutex locks. */
typedef struct iw3_av_sid_render iw3_av_sid_render;

/* Creates a new SID render for path, song (0 for the tune's own start song), and declared stream length seconds
   (e.g. C64_SID_STREAM_SECONDS). Returns NULL on failure. Caller holds 1 reference; release with
   iw3_av_sid_render_release. */
iw3_av_sid_render* iw3_own_sid_render(dd_string path, int32_t song, double seconds);

const iw3_av_sid_render* iw3_av_sid_render_retain(const iw3_av_sid_render* render);
void iw3_av_sid_render_release(const iw3_av_sid_render* render);

/* Returns the underlying lib64 c64_sid_render* for monitor queries. Valid while render is retained. */
c64_sid_render* iw3_av_sid_render_handle(const iw3_av_sid_render* render);

/* Scans the tune's duration in the background and publishes it to render via c64_sid_render_set_length.
   Stops early if cancel advances past generation. Returns true if a finite end was found. */
bool iw3_finish_sid_length(iw3_av_sid_render* render, const iw3_cancel* cancel, uint32_t generation);

/* Opens a WAV-framed iw3_rendered_audio_stream reading from render (retaining render for the stream's lifetime).
   Returns NULL if render is NULL or allocation fails. */
iw3_rendered_audio_stream* iw3_open_sid_audio_stream(iw3_av_sid_render* render);

/* ---- Retro classification and shown-tune coordination (port of Retro.h/.cpp) ------------------------------- */

typedef enum iw3_retro_preview
{
	IW3_PREVIEW_NONE = 0,
	IW3_PREVIEW_COMMODORE,
	IW3_PREVIEW_SID,
	IW3_PREVIEW_TRACKER,
	IW3_PREVIEW_DOCUMENT
} iw3_retro_preview;

bool iw3_retro_is_sid(dd_string path);
bool iw3_retro_is_tracker(dd_string path);
bool iw3_retro_is_commodore(dd_string path);
bool iw3_retro_is_rendered(dd_string path);
iw3_retro_preview iw3_retro_preview_of(dd_string path, iw3_item_kind kind);

/* The tune the canvas shows, which the player plays: song is 1-based, or 0 for the tune's own start song. */
void iw3_retro_show_tune(dd_string path, int32_t song);
void iw3_retro_forget_tune(void);
int32_t iw3_retro_shown_song(dd_string path);

/* Returns a retained reference to the active render for path if it is the shown tune, or NULL. Caller must release. */
const iw3_av_sid_render* iw3_retro_playing_sid(dd_string path);
const iw3_av_sid_render* iw3_retro_current_sid(void);
const iw3_tracker_tune_render* iw3_retro_playing_tracker(dd_string path);
const iw3_tracker_tune_render* iw3_retro_current_tracker(void);

/* Opens a WAV-framed rendered stream for path if it is a SID or tracker file, else NULL.
   cancel/generation abandon a SID duration scan if the tune is no longer shown. */
iw3_rendered_audio_stream* iw3_retro_rendered_stream(dd_string path, const iw3_cancel* cancel, uint32_t generation);

/* Populates metadata fields from a SID or tracker file's header. */
void iw3_retro_describe(dd_string path, iw3_item_metadata* metadata);

#ifdef __cplusplus
}
#endif

#endif
