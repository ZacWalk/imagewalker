// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Direct libopenmpt playback with bounded PCM and immutable pattern/sample monitor snapshots - how far
// through its row each is, and the patterns either side - how the patterns use the module's samples and
// instruments, and which channels they leave empty.

#ifndef IW3_AV_TRACKER_H
#define IW3_AV_TRACKER_H

#include "av_pcm.h"

#ifdef __cplusplus
extern "C"
{
#endif

enum
{
	IW3_TRACKER_SAMPLE_RATE = 48000,
	IW3_TRACKER_HIGHEST_NOTE = 120,
	IW3_SHARED_TRACKER_DETAILS = IW3_SHARED_FIRST_MODULE + 1,
	IW3_SHARED_TRACKER_PATTERN = IW3_SHARED_FIRST_MODULE + 2,
	IW3_SHARED_TRACKER_RENDER = IW3_SHARED_FIRST_MODULE + 3
};

/* Whether a file's extension is one of the tracker formats ImageWalker plays. */
bool iw3_is_tracker_extension(dd_string extension);

/* How the patterns play one sample or instrument: how many notes start it, the lowest and highest of them, and
   on how many channels. A sample no note plays has none of these. */
typedef struct iw3_tracker_bank_use
{
	int32_t notes;
	int32_t lowest;
	int32_t highest;
	int32_t channels;
} iw3_tracker_bank_use;

typedef struct iw3_tracker_tune_details
{
	iw3_shared shared; /* kind IW3_SHARED_TRACKER_DETAILS */
	dd_string title;
	dd_string artist;
	dd_string type;
	dd_string tracker;
	dd_string message;
	dd_string date;
	/* One of the module's pattern cells as the decoder writes it - note, instrument, volume and effect - which it
	   writes at one width for the whole module, so this is what the pattern grid is sized by. */
	dd_string cell;
	iw3_array channels;       /* dd_string */
	iw3_array empty_channels; /* uint8_t (0 or 1); empty when too large */
	iw3_array samples;        /* dd_string */
	iw3_array instruments;    /* dd_string */
	iw3_array sample_use;     /* iw3_tracker_bank_use */
	iw3_array instrument_use; /* iw3_tracker_bank_use */
	iw3_array orders;         /* int32_t */
	double duration;
	int32_t patterns;
	dd_arena arena; /* owns strings */
} iw3_tracker_tune_details;

const iw3_tracker_tune_details* iw3_tracker_tune_details_retain(const iw3_tracker_tune_details* d);
void iw3_tracker_tune_details_release(const iw3_tracker_tune_details* d);

typedef struct iw3_tracker_channel_mix
{
	iw3_array muted; /* uint8_t (0 or 1) */
	int32_t solo;    /* -1: no solo */
} iw3_tracker_channel_mix;

void iw3_tracker_channel_mix_init(iw3_tracker_channel_mix* mix);
void iw3_tracker_channel_mix_free(iw3_tracker_channel_mix* mix);
dd_status iw3_tracker_channel_mix_copy(iw3_tracker_channel_mix* dst, const iw3_tracker_channel_mix* src);
bool iw3_tracker_channel_mix_equal(const iw3_tracker_channel_mix* a, const iw3_tracker_channel_mix* b);
bool iw3_tracker_channel_mix_is_silent(const iw3_tracker_channel_mix* mix, int32_t channel);

typedef struct iw3_tracker_pattern_cell
{
	dd_string text;
	dd_string highlight;
	int32_t instrument;
} iw3_tracker_pattern_cell;

typedef struct iw3_tracker_pattern
{
	iw3_shared shared; /* kind IW3_SHARED_TRACKER_PATTERN */
	int32_t index;
	int32_t rows;
	int32_t channels;
	iw3_array cells; /* iw3_tracker_pattern_cell */
	dd_arena text_arena;
} iw3_tracker_pattern;

const iw3_tracker_pattern* iw3_tracker_pattern_retain(const iw3_tracker_pattern* p);
void iw3_tracker_pattern_release(const iw3_tracker_pattern* p);

typedef struct iw3_tracker_frame_state
{
	int32_t order;
	int32_t row;
	/* How far through the row the moment is, from 0 as it starts towards 1 as the next does. */
	double row_progress;
	int32_t speed;
	double tempo;
	iw3_array levels; /* float */
	const iw3_tracker_pattern* pattern;
	/* The pattern played before this one, and the last of its rows played; and the pattern the order list plays
	   after it. NULL where there is none. */
	const iw3_tracker_pattern* previous_pattern;
	int32_t previous_row;
	const iw3_tracker_pattern* next_pattern;
} iw3_tracker_frame_state;

void iw3_tracker_frame_state_init(iw3_tracker_frame_state* state);
void iw3_tracker_frame_state_free(iw3_tracker_frame_state* state);
dd_status iw3_tracker_frame_state_copy(iw3_tracker_frame_state* dst, const iw3_tracker_frame_state* src);

typedef struct iw3_tracker_tune_render iw3_tracker_tune_render;

/* Creates a tracker render for path. optional_file may be NULL (in which case load() reads path from disk).
   If non-NULL, optional_file is borrowed during load() (caller must keep it valid until load() completes).
   Returns NULL on allocation failure. Caller holds 1 reference; release with iw3_tracker_tune_render_release. */
iw3_tracker_tune_render* iw3_tracker_tune_render_create(dd_string path, const dd_file_reader* optional_file);
const iw3_tracker_tune_render* iw3_tracker_tune_render_retain(const iw3_tracker_tune_render* render);
void iw3_tracker_tune_render_release(const iw3_tracker_tune_render* render);

bool iw3_tracker_tune_render_load(iw3_tracker_tune_render* render);
iw3_rendered_audio_format iw3_tracker_tune_render_format(const iw3_tracker_tune_render* render);
uint64_t iw3_tracker_tune_render_sample_count(const iw3_tracker_tune_render* render);
size_t iw3_tracker_tune_render_read(iw3_tracker_tune_render* render, uint64_t first, dd_slice_f32 out);
dd_string iw3_tracker_tune_render_path(const iw3_tracker_tune_render* render);
void iw3_tracker_tune_render_describe(const iw3_tracker_tune_render* render, struct iw3_av_media_info* info);

/* Returns a retained reference to the tune details, or NULL if not yet loaded. Caller must release. */
const iw3_tracker_tune_details* iw3_tracker_tune_render_details(const iw3_tracker_tune_render* render);

/* Populates out (caller must have initialized it) with the snapshot at seconds. Returns false if unavailable.
   Caller must call iw3_tracker_frame_state_free(out). */
bool iw3_tracker_tune_render_frame_at(const iw3_tracker_tune_render* render, double seconds,
                                      iw3_tracker_frame_state* out);

uint64_t iw3_tracker_tune_render_revision(const iw3_tracker_tune_render* render);
void iw3_tracker_tune_render_mix(iw3_tracker_tune_render* render, const iw3_tracker_channel_mix* mix);
void iw3_tracker_tune_render_mix_get(const iw3_tracker_tune_render* render, iw3_tracker_channel_mix* out);

/* Opens a WAV-framed iw3_rendered_audio_stream reading from render (retaining render for the stream's lifetime). */
iw3_rendered_audio_stream* iw3_open_tracker_audio_stream(iw3_tracker_tune_render* render);

#ifdef __cplusplus
}
#endif

#endif
