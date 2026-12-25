// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Audio spectrum FFT, logarithmic frequency binning, refresh-rate-independent attack/decay
// smoothing, and thread-safe PCM AudioScope feeding.
// The spectrum calculation comes from AudioScope.cpp.

#include "av_visualizer.h"

#include "libdesktop/sys/atomic.h"

#include <math.h>
#include <string.h>

static sys_mutex g_freq_scale_mutex;
static uint32_t g_freq_scale_ready = 0;
static uint32_t g_freq_scale_init_count = 0;
static int32_t g_freq_scale[IW3_AV_VISUALIZER_BAR_COUNT + 1];

static float g_window[IW3_AV_FFT_BUFFER_SIZE];
static uint16_t g_reversed[IW3_AV_FFT_BUFFER_SIZE];
static float g_twiddle_r[IW3_AV_FFT_BUFFER_SIZE - 1];
static float g_twiddle_i[IW3_AV_FFT_BUFFER_SIZE - 1];

static void init_fft_tables(void)
{
	const size_t n = IW3_AV_FFT_BUFFER_SIZE;
	const double two_pi = 6.28318530717958647692;
	for (size_t i = 0; i < n; ++i)
	{
		g_window[i] = 0.5f * (1.0f - (float)cos(two_pi * (double)i / (double)(n - 1)));
		g_reversed[i] = (uint16_t)(((size_t)g_reversed[i >> 1] >> 1) | ((i & 1) * (n >> 1)));
	}

	/* Each stage keeps its original float recurrence, in consecutive runs of 1, 2, 4, ... roots. */
	for (size_t half = 1; half < n; half <<= 1)
	{
		const double angle = -two_pi / (double)(2 * half);
		const float wlen_r = (float)cos(angle);
		const float wlen_i = (float)sin(angle);
		float wr = 1.0f;
		float wi = 0.0f;
		for (size_t k = 0; k < half; ++k)
		{
			g_twiddle_r[half - 1 + k] = wr;
			g_twiddle_i[half - 1 + k] = wi;
			const float next_wr = wr * wlen_r - wi * wlen_i;
			wi = wr * wlen_i + wi * wlen_r;
			wr = next_wr;
		}
	}
}

static void ensure_tables(void)
{
	if (sys_atomic_load_u32(&g_freq_scale_ready) != 0u)
	{
		return;
	}

	sys_mutex_lock_exclusive(&g_freq_scale_mutex);
	if (g_freq_scale_ready == 0u)
	{
		const double min_bin = 1.0;
		const double max_bin = (double)(IW3_AV_FFT_BUFFER_SIZE / 2);
		const double ratio = max_bin / min_bin;

		g_freq_scale[0] = 1;
		for (size_t i = 1; i <= IW3_AV_VISUALIZER_BAR_COUNT; ++i)
		{
			const double t = (double)i / (double)IW3_AV_VISUALIZER_BAR_COUNT;
			int32_t bin = (int32_t)llround(min_bin * pow(ratio, t));
			if (bin <= g_freq_scale[i - 1])
			{
				bin = g_freq_scale[i - 1] + 1;
			}
			if (bin > IW3_AV_FFT_BUFFER_SIZE / 2)
			{
				bin = IW3_AV_FFT_BUFFER_SIZE / 2;
			}
			g_freq_scale[i] = bin;
		}

		init_fft_tables();
		sys_atomic_add_u32(&g_freq_scale_init_count, 1u);
		sys_atomic_store_u32(&g_freq_scale_ready, 1u);
	}
	sys_mutex_unlock_exclusive(&g_freq_scale_mutex);
}

const int32_t* iw3_av_visualizer_frequency_scale(void)
{
	ensure_tables();
	return g_freq_scale;
}

uint32_t iw3_av_visualizer_frequency_scale_init_count(void)
{
	return sys_atomic_load_u32(&g_freq_scale_init_count);
}

/* The windowing pass has already written the samples in bit-reversed order. */
static void fft_radix2(float* real, float* imag)
{
	const size_t n = IW3_AV_FFT_BUFFER_SIZE;
	for (size_t len = 2; len <= n; len <<= 1)
	{
		const size_t half = len >> 1;

		for (size_t i = 0; i < n; i += len)
		{
			for (size_t k = 0; k < half; ++k)
			{
				const float wr = g_twiddle_r[half - 1 + k];
				const float wi = g_twiddle_i[half - 1 + k];
				const size_t even = i + k;
				const size_t odd = even + half;
				const float tr = wr * real[odd] - wi * imag[odd];
				const float ti = wr * imag[odd] + wi * real[odd];

				real[odd] = real[even] - tr;
				imag[odd] = imag[even] - ti;
				real[even] += tr;
				imag[even] += ti;
			}
		}
	}
}

static void push_frame(iw3_av_visualizer* self, const iw3_av_visualizer_frame* frame)
{
	if (self->count == IW3_AV_VISUALIZER_QUEUE_CAP)
	{
		self->head = (self->head + 1u) % IW3_AV_VISUALIZER_QUEUE_CAP;
		--self->count;
	}
	const size_t tail = (self->head + self->count) % IW3_AV_VISUALIZER_QUEUE_CAP;
	self->queue[tail] = *frame;
	++self->count;
}

void iw3_av_visualizer_init(iw3_av_visualizer* self)
{
	LD_CHECK(self != NULL);
	memset(self, 0, sizeof(*self));
	ensure_tables();
}

void iw3_av_visualizer_clear(iw3_av_visualizer* self)
{
	LD_CHECK(self != NULL);
	self->head = 0;
	self->count = 0;
	memset(&self->current, 0, sizeof(self->current));
	memset(&self->target, 0, sizeof(self->target));
	memset(self->levels, 0, sizeof self->levels);
	self->last_step_time = 0.0;
	self->has_stepped = false;
}

static void analyse_window_to_bars(float* real, int32_t out_bars[IW3_AV_VISUALIZER_BAR_COUNT])
{
	float imag[IW3_AV_FFT_BUFFER_SIZE] = {0};

	fft_radix2(real, imag);

	for (size_t b = 0; b < IW3_AV_VISUALIZER_BAR_COUNT; ++b)
	{
		const int32_t bin_start = g_freq_scale[b];
		const int32_t bin_end = g_freq_scale[b + 1];
		float peak_power = 0.0f;

		for (int32_t k = bin_start; k < bin_end; ++k)
		{
			const float power = real[k] * real[k] + imag[k] * imag[k];
			if (power > peak_power)
			{
				peak_power = power;
			}
		}

		const float peak = sqrtf(peak_power) / (float)(IW3_AV_FFT_BUFFER_SIZE / 2);
		out_bars[b] = iw3_clamp_i32((int32_t)lroundf(peak * 1000.0f), 0, 1000);
	}
}

size_t iw3_av_visualizer_update(iw3_av_visualizer* self, dd_view_i16 stereo, int32_t sample_rate, double time)
{
	LD_CHECK(self != NULL);
	ensure_tables();

	const size_t frames = stereo.len / 2u;
	if (stereo.p == NULL || frames < IW3_AV_FFT_BUFFER_SIZE || sample_rate <= 0)
	{
		return 0;
	}

	size_t consumed = 0;

	while (consumed + IW3_AV_FFT_BUFFER_SIZE <= frames)
	{
		iw3_av_visualizer_frame frame;
		memset(&frame, 0, sizeof(frame));
		frame.time = time + ((double)consumed + IW3_AV_FFT_BUFFER_SIZE / 2.0) / (double)sample_rate;

		for (size_t ch = 0; ch < 2u; ++ch)
		{
			float windowed[IW3_AV_FFT_BUFFER_SIZE];
			for (size_t i = 0; i < IW3_AV_FFT_BUFFER_SIZE; ++i)
			{
				const float sample = (float)stereo.p[(consumed + i) * 2u + ch] / 32768.0f;
				windowed[g_reversed[i]] = sample * g_window[i];
			}
			analyse_window_to_bars(windowed, frame.data[ch]);
		}

		push_frame(self, &frame);
		consumed += IW3_AV_FFT_BUFFER_SIZE;
	}

	return consumed;
}

size_t iw3_av_visualizer_update_float(iw3_av_visualizer* self, dd_view_f32 stereo, int32_t sample_rate, double time)
{
	LD_CHECK(self != NULL);
	ensure_tables();

	const size_t frames = stereo.len / 2u;
	if (stereo.p == NULL || frames < IW3_AV_FFT_BUFFER_SIZE || sample_rate <= 0)
	{
		return 0;
	}

	size_t consumed = 0;

	while (consumed + IW3_AV_FFT_BUFFER_SIZE <= frames)
	{
		iw3_av_visualizer_frame frame;
		memset(&frame, 0, sizeof(frame));
		frame.time = time + ((double)consumed + IW3_AV_FFT_BUFFER_SIZE / 2.0) / (double)sample_rate;

		for (size_t ch = 0; ch < 2u; ++ch)
		{
			float windowed[IW3_AV_FFT_BUFFER_SIZE];
			for (size_t i = 0; i < IW3_AV_FFT_BUFFER_SIZE; ++i)
			{
				const float sample = stereo.p[(consumed + i) * 2u + ch];
				windowed[g_reversed[i]] = sample * g_window[i];
			}
			analyse_window_to_bars(windowed, frame.data[ch]);
		}

		push_frame(self, &frame);
		consumed += IW3_AV_FFT_BUFFER_SIZE;
	}

	return consumed;
}

bool iw3_av_visualizer_step_dt(iw3_av_visualizer* self, double time, double elapsed)
{
	LD_CHECK(self != NULL);

	double dt = 0.016;
	if (elapsed > 0.0)
	{
		dt = iw3_clamp_f64(elapsed, 0.0, 0.25);
	}
	else if (self->has_stepped)
	{
		dt = iw3_clamp_f64(time - self->last_step_time, 0.0, 0.25);
	}
	self->last_step_time = time;
	self->has_stepped = true;

	iw3_av_visualizer_frame target;
	memset(&target, 0, sizeof(target));
	bool have_target = false;

	/* Decode runs ahead of the speakers. Keep future windows queued even on a second paint. */
	while (self->count > 0)
	{
		const iw3_av_visualizer_frame* front = &self->queue[self->head];
		if (front->time > time)
		{
			break;
		}
		/* Preserve short transients between paints, not peaks from before a UI stall. */
		if (!have_target || time - self->target.time > 0.050)
		{
			target = *front;
		}
		else
		{
			for (size_t ch = 0; ch < 2u; ++ch)
			{
				for (size_t b = 0; b < IW3_AV_VISUALIZER_BAR_COUNT; ++b)
				{
					target.data[ch][b] = iw3_max_i32(target.data[ch][b], front->data[ch][b]);
				}
			}
		}
		self->target = *front;
		have_target = true;
		self->head = (self->head + 1u) % IW3_AV_VISUALIZER_QUEUE_CAP;
		--self->count;
	}

	if (!have_target && self->count != 0 && time - self->target.time <= 0.050)
	{
		target = self->target;
	}

	const double attack_alpha = 1.0 - exp(-dt / 0.020);
	const double decay_alpha = 1.0 - exp(-dt / 0.120);
	bool any_active = have_target;

	for (size_t ch = 0; ch < 2u; ++ch)
	{
		for (size_t b = 0; b < IW3_AV_VISUALIZER_BAR_COUNT; ++b)
		{
			const double cur = self->levels[ch][b];
			const double tgt = (double)target.data[ch][b];
			const double alpha = tgt > cur ? attack_alpha : decay_alpha;
			self->levels[ch][b] = cur + (tgt - cur) * alpha;
			const int32_t next = iw3_clamp_i32((int32_t)llround(self->levels[ch][b]), 0, 1000);
			any_active = any_active || self->current.data[ch][b] != 0 || next > 0;
			self->current.data[ch][b] = next;
		}
	}

	self->current.time = time;
	return any_active;
}

bool iw3_av_visualizer_step(iw3_av_visualizer* self, double time)
{
	return iw3_av_visualizer_step_dt(self, time, 0.0);
}

bool iw3_av_visualizer_at_rest(const iw3_av_visualizer* self)
{
	LD_CHECK(self != NULL);
	for (size_t ch = 0; ch < 2u; ++ch)
	{
		for (size_t b = 0; b < IW3_AV_VISUALIZER_BAR_COUNT; ++b)
		{
			if (self->current.data[ch][b] != 0)
			{
				return false;
			}
		}
	}
	return true;
}

void iw3_av_visualizer_test_push_frame(iw3_av_visualizer* self, const iw3_av_visualizer_frame* frame)
{
	LD_CHECK(self != NULL);
	LD_CHECK(frame != NULL);
	push_frame(self, frame);
}

iw3_av_visualizer_frame iw3_av_visualizer_test_current_frame(const iw3_av_visualizer* self)
{
	LD_CHECK(self != NULL);
	return self->current;
}

/* ---- AudioScope ---------------------------------------------------------------------------------------------- */

enum
{
	IW3_SCOPE_TICKS_PER_SECOND = 10000000,
	IW3_SCOPE_GAP_ALLOWED = IW3_SCOPE_TICKS_PER_SECOND / 50,
	IW3_SCOPE_SILENCE_AFTER = IW3_SCOPE_TICKS_PER_SECOND / 5
};

static float scope_sample_at(const uint8_t* frame, iw3_audio_scope_sample_format format, uint32_t channel)
{
	switch (format)
	{
	case IW3_AUDIO_SCOPE_S16:
	{
		int16_t value = 0;
		memcpy(&value, frame + (size_t)channel * 2u, sizeof(value));
		return (float)value / 32768.0f;
	}
	case IW3_AUDIO_SCOPE_S32:
	{
		int32_t value = 0;
		memcpy(&value, frame + (size_t)channel * 4u, sizeof(value));
		return (float)((double)value / 2147483648.0);
	}
	case IW3_AUDIO_SCOPE_F32:
	{
		float value = 0.0f;
		memcpy(&value, frame + (size_t)channel * 4u, sizeof(value));
		return value;
	}
	}
	return 0.0f;
}

void iw3_audio_scope_init(iw3_audio_scope* self)
{
	LD_CHECK(self != NULL);
	memset(self, 0, sizeof(*self));
	iw3_array_init(&self->pending, sizeof(float));
	iw3_av_visualizer_init(&self->spectrum);
}

void iw3_audio_scope_free(iw3_audio_scope* self)
{
	if (self == NULL)
	{
		return;
	}
	iw3_array_free(&self->pending);
}

void iw3_audio_scope_feed(iw3_audio_scope* self, dd_view_u8 samples, uint32_t sample_rate, uint32_t channels,
                          iw3_audio_scope_sample_format format, int64_t time)
{
	LD_CHECK(self != NULL);
	if (channels == 0 || sample_rate == 0 || samples.p == NULL)
	{
		return;
	}
	const uint32_t sample_bytes = format == IW3_AUDIO_SCOPE_S16 ? 2u : 4u;
	const uint32_t frame_bytes = channels * sample_bytes;
	const size_t count = samples.len / frame_bytes;
	if (count == 0)
	{
		return;
	}

	sys_mutex_lock_exclusive(&self->mutex);
	const size_t pending_frames = self->pending.count / 2u;
	const int64_t expected = self->rate != 0 ? self->pending_time + (int64_t)pending_frames *
	                                                                    IW3_SCOPE_TICKS_PER_SECOND / (int64_t)self->rate
	                                         : time;
	const int64_t diff = time >= expected ? time - expected : expected - time;

	if (self->rate != sample_rate || self->pending.count == 0 || diff > IW3_SCOPE_GAP_ALLOWED)
	{
		iw3_array_clear(&self->pending);
		self->rate = sample_rate;
		self->pending_time = time;
	}

	if (iw3_array_reserve(&self->pending, self->pending.count + count * 2u) == DD_OK)
	{
		for (size_t i = 0; i < count; ++i)
		{
			const uint8_t* frame = samples.p + i * frame_bytes;
			const float left = scope_sample_at(frame, format, 0);
			const float right = channels > 1u ? scope_sample_at(frame, format, 1) : left;
			float* lp = (float*)iw3_array_push(&self->pending);
			float* rp = (float*)iw3_array_push(&self->pending);
			if (lp != NULL && rp != NULL)
			{
				*lp = left;
				*rp = right;
			}
		}
	}

	const size_t available_frames = self->pending.count / 2u;
	if (available_frames >= IW3_AV_FFT_BUFFER_SIZE)
	{
		const double start_seconds = (double)self->pending_time / (double)IW3_SCOPE_TICKS_PER_SECOND;
		const size_t used = iw3_av_visualizer_update_float(&self->spectrum,
		                                                   dd_view_f32_make((const float*)(const void*)self->pending.p,
		                                                                    self->pending.count),
		                                                   (int32_t)self->rate, start_seconds);
		if (used > 0)
		{
			iw3_array_remove_range(&self->pending, 0, used * 2u);
			self->pending_time += (int64_t)used * IW3_SCOPE_TICKS_PER_SECOND / (int64_t)self->rate;
			self->last_fed_end = self->pending_time;
			self->has_fed = true;
		}
	}
	sys_mutex_unlock_exclusive(&self->mutex);
}

void iw3_audio_scope_reset(iw3_audio_scope* self)
{
	LD_CHECK(self != NULL);
	sys_mutex_lock_exclusive(&self->mutex);
	iw3_array_clear(&self->pending);
	self->has_fed = false;
	iw3_av_visualizer_clear(&self->spectrum);
	sys_mutex_unlock_exclusive(&self->mutex);
}

bool iw3_audio_scope_step(iw3_audio_scope* self, int64_t time, double elapsed)
{
	LD_CHECK(self != NULL);
	sys_mutex_lock_exclusive(&self->mutex);
	const double seconds = (double)time / (double)IW3_SCOPE_TICKS_PER_SECOND;
	if (self->has_fed && time > self->last_fed_end + IW3_SCOPE_SILENCE_AFTER)
	{
		iw3_av_visualizer_frame silence;
		memset(&silence, 0, sizeof(silence));
		silence.time = seconds;
		iw3_av_visualizer_test_push_frame(&self->spectrum, &silence);
		self->has_fed = false;
	}
	const bool active = iw3_av_visualizer_step_dt(&self->spectrum, seconds, elapsed);
	sys_mutex_unlock_exclusive(&self->mutex);
	return active;
}

iw3_audio_scope_levels iw3_audio_scope_levels_get(iw3_audio_scope* self)
{
	LD_CHECK(self != NULL);
	iw3_audio_scope_levels result;
	memset(&result, 0, sizeof(result));

	sys_mutex_lock_shared(&self->mutex);
	const iw3_av_visualizer_frame current = iw3_av_visualizer_test_current_frame(&self->spectrum);
	sys_mutex_unlock_shared(&self->mutex);

	for (size_t ch = 0; ch < 2u; ++ch)
	{
		for (size_t i = 0; i < IW3_AV_VISUALIZER_BAR_COUNT; ++i)
		{
			result.data[ch][i] = iw3_clamp_f32((float)current.data[ch][i] / 444.0f, 0.0f, 1.0f);
		}
	}
	return result;
}

bool iw3_audio_scope_at_rest(iw3_audio_scope* self)
{
	LD_CHECK(self != NULL);
	sys_mutex_lock_shared(&self->mutex);
	const bool rest = iw3_av_visualizer_at_rest(&self->spectrum);
	sys_mutex_unlock_shared(&self->mutex);
	return rest;
}

void iw3_audio_scope_measure(dd_view_f32 window, float out_bars[IW3_AV_VISUALIZER_BAR_COUNT])
{
	for (size_t i = 0; i < IW3_AV_VISUALIZER_BAR_COUNT; ++i)
	{
		out_bars[i] = 0.0f;
	}
	if (window.p == NULL || window.len < IW3_AV_FFT_BUFFER_SIZE)
	{
		return;
	}

	float* stereo = (float*)dd_alloc(iw3_alloc_process(), sizeof(float) * IW3_AV_FFT_BUFFER_SIZE * 2u);
	iw3_av_visualizer* spectrum = (iw3_av_visualizer*)dd_alloc(iw3_alloc_process(), sizeof(iw3_av_visualizer));
	if (stereo == NULL || spectrum == NULL)
	{
		if (stereo != NULL)
		{
			dd_free(iw3_alloc_process(), stereo, sizeof(float) * IW3_AV_FFT_BUFFER_SIZE * 2u);
		}
		if (spectrum != NULL)
		{
			dd_free(iw3_alloc_process(), spectrum, sizeof(iw3_av_visualizer));
		}
		return;
	}
	for (size_t i = 0; i < IW3_AV_FFT_BUFFER_SIZE; ++i)
	{
		stereo[i * 2u] = window.p[i];
		stereo[i * 2u + 1u] = window.p[i];
	}

	iw3_av_visualizer_init(spectrum);
	(void)iw3_av_visualizer_update_float(spectrum, dd_view_f32_make(stereo, IW3_AV_FFT_BUFFER_SIZE * 2u), 48000, 0.0);
	(void)iw3_av_visualizer_step_dt(spectrum, 1.0, 1.0);
	const iw3_av_visualizer_frame current = iw3_av_visualizer_test_current_frame(spectrum);
	dd_free(iw3_alloc_process(), spectrum, sizeof(iw3_av_visualizer));
	dd_free(iw3_alloc_process(), stereo, sizeof(float) * IW3_AV_FFT_BUFFER_SIZE * 2u);

	for (size_t i = 0; i < IW3_AV_VISUALIZER_BAR_COUNT; ++i)
	{
		out_bars[i] = iw3_clamp_f32((float)current.data[0][i] / 444.0f, 0.0f, 1.0f);
	}
}
