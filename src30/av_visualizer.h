// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Audio spectrum data, its FFT/bar computation, and the thread-safe audio scope that feeds
// interleaved playback PCM into the 64-bar FFT spectrum visualizer. Drawing is handled by libdesktop's
// UI_CHART spectrum style or a UI canvas.

#ifndef IW3_AV_VISUALIZER_H
#define IW3_AV_VISUALIZER_H

#include "iw3_base.h"
#include "libdesktop/sys/sync.h"

#ifdef __cplusplus
extern "C"
{
#endif

enum
{
	IW3_AV_FFT_BUFFER_SIZE_LOG = 10,
	IW3_AV_FFT_BUFFER_SIZE = 1024,
	IW3_AV_VISUALIZER_BAR_COUNT = 32,
	/* Half a second of device and decoder lead even at 192 kHz. */
	IW3_AV_VISUALIZER_QUEUE_CAP = 128,
	IW3_AV_VISUALIZER_MIN_SAMPLE_BYTES = IW3_AV_FFT_BUFFER_SIZE * 4
};

/* One spectrum snapshot at a presentation time: stereo bar levels in [0, 1000]. */
typedef struct iw3_av_visualizer_frame
{
	double time;
	int32_t data[2][IW3_AV_VISUALIZER_BAR_COUNT];
} iw3_av_visualizer_frame;

/* Spectrum analyser state. Zero-initialized or initialized with iw3_av_visualizer_init.
   Not thread-safe; call from the owning player/UI context. */
typedef struct iw3_av_visualizer
{
	iw3_av_visualizer_frame queue[IW3_AV_VISUALIZER_QUEUE_CAP];
	size_t head;
	size_t count;
	iw3_av_visualizer_frame current;
	iw3_av_visualizer_frame target;
	double levels[2][IW3_AV_VISUALIZER_BAR_COUNT];
	double last_step_time;
	bool has_stepped;
} iw3_av_visualizer;

/* Resets the visualizer state to empty. */
void iw3_av_visualizer_init(iw3_av_visualizer* self);

/* Clears all queued frames and resets the current bars to zero. */
void iw3_av_visualizer_clear(iw3_av_visualizer* self);

/* Analyses interleaved 16-bit stereo PCM samples (2 samples per frame) at sample_rate and queues spectrum frames
   timestamped from time. Returns the number of stereo sample frames consumed. */
size_t iw3_av_visualizer_update(iw3_av_visualizer* self, dd_view_i16 stereo, int32_t sample_rate, double time);

/* Analyses interleaved float stereo PCM samples (2 samples per frame) at sample_rate and queues spectrum frames
   timestamped from time. Returns the number of stereo sample frames consumed. */
size_t iw3_av_visualizer_update_float(iw3_av_visualizer* self, dd_view_f32 stereo, int32_t sample_rate, double time);

/* Advances the smoothed bar levels toward the queued frames up to time.
   Returns true if the current frame is non-zero or updated. */
bool iw3_av_visualizer_step(iw3_av_visualizer* self, double time);

/* Advances the smoothed bar levels using an explicit elapsed step in seconds (or <= 0 to derive from time). */
bool iw3_av_visualizer_step_dt(iw3_av_visualizer* self, double time, double elapsed);

/* Whether every bar in the current smoothed frame is zero. */
bool iw3_av_visualizer_at_rest(const iw3_av_visualizer* self);

/* Returns the immutable logarithmic frequency bin edge table of length IW3_AV_VISUALIZER_BAR_COUNT + 1.
   Initialized once on first call, thread-safe. */
const int32_t* iw3_av_visualizer_frequency_scale(void);

/* Returns how many times the frequency scale table has been initialized (at most 1). */
uint32_t iw3_av_visualizer_frequency_scale_init_count(void);

/* Pushes a synthetic frame into the queue for testing. */
void iw3_av_visualizer_test_push_frame(iw3_av_visualizer* self, const iw3_av_visualizer_frame* frame);

/* Returns the current smoothed frame. */
iw3_av_visualizer_frame iw3_av_visualizer_test_current_frame(const iw3_av_visualizer* self);

/* ---- Thread-safe AudioScope (port of AudioScope.h/.cpp) ----------------------------------------------------- */

typedef enum iw3_audio_scope_sample_format
{
	IW3_AUDIO_SCOPE_F32 = 0,
	IW3_AUDIO_SCOPE_S16 = 1,
	IW3_AUDIO_SCOPE_S32 = 2
} iw3_audio_scope_sample_format;

typedef struct iw3_audio_scope_levels
{
	float data[2][IW3_AV_VISUALIZER_BAR_COUNT];
} iw3_audio_scope_levels;

/* Thread-safe scope fed by the player's audio thread and stepped/read on the UI thread.
   Initialize with iw3_audio_scope_init and free with iw3_audio_scope_free. */
typedef struct iw3_audio_scope
{
	sys_mutex mutex;
	iw3_array pending; /* float, interleaved stereo */
	int64_t pending_time;
	uint32_t rate;
	int64_t last_fed_end;
	bool has_fed;
	iw3_av_visualizer spectrum;
} iw3_audio_scope;

void iw3_audio_scope_init(iw3_audio_scope* self);
void iw3_audio_scope_free(iw3_audio_scope* self);

/* Interleaved samples in format, the first heard at time (100ns ticks). Thread-safe. */
void iw3_audio_scope_feed(iw3_audio_scope* self, dd_view_u8 samples, uint32_t sample_rate, uint32_t channels,
                          iw3_audio_scope_sample_format format, int64_t time);

/* Forgets pending samples and clears queued frames, for a seek. Thread-safe. */
void iw3_audio_scope_reset(iw3_audio_scope* self);

/* Steps the bars to what is heard at time (100ns ticks), elapsed seconds after the last step; true if active. */
bool iw3_audio_scope_step(iw3_audio_scope* self, int64_t time, double elapsed);

/* Normalized bar levels in [0.0f, 1.0f] for left (0) and right (1) channels. Thread-safe. */
iw3_audio_scope_levels iw3_audio_scope_levels_get(iw3_audio_scope* self);

/* Whether every bar has fallen to nothing. Thread-safe. */
bool iw3_audio_scope_at_rest(iw3_audio_scope* self);

/* Test seam: measures one window of mono float samples (at least IW3_AV_FFT_BUFFER_SIZE) into normalized bars. */
void iw3_audio_scope_measure(dd_view_f32 window, float out_bars[IW3_AV_VISUALIZER_BAR_COUNT]);

#ifdef __cplusplus
}
#endif

#endif
