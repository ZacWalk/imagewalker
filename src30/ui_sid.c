// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: A SID monitor in ImageWalker's theme colours, drawn as panels of the media stack: the file's other tunes,
// each voice's waveform, note, envelope and ADSR, the chip's output, its filter and volume, and the registers the
// tune writes - with the tune selector and per-voice mute and solo as controls (RetroView.cpp).

#include "ui_sid.h"

#include "app.h"
#include "app_command_ids.h"
#include "app_commands.h"
#include "model_display.h"
#include "ui_music.h"
#include "ui_view.h"

#include "libdesktop/ui/snapshot.h"

#include <math.h>
#include <stdio.h>

static const float IW3_SID_SILENCED_ALPHA = 0.45f;
static const double IW3_SID_TEXT_REFRESH_SECONDS = 0.1;

enum
{
	IW3_SID_REG_COLUMNS = 7,
	IW3_SID_REG_ROWS = (C64_SID_REGISTER_COUNT + IW3_SID_REG_COLUMNS - 1) / IW3_SID_REG_COLUMNS,
	IW3_SID_VOICE_REG_COUNT = 7,
	IW3_SID_REG_VOICE_COLUMNS = 3,
	IW3_SID_REG_VOICE_ROWS = IW3_SID_VOICE_REG_COUNT +
	                         (C64_SID_REGISTER_COUNT - IW3_SID_VOICE_REG_COUNT * 3 + IW3_SID_REG_VOICE_COLUMNS - 1) /
	                             IW3_SID_REG_VOICE_COLUMNS,
	IW3_SID_ACTIVITY_FRAMES = 6,
	IW3_SID_SCOPE_WINDOW = 2048,
	IW3_SID_SCOPE_VISIBLE = 1024
};

static const char* const IW3_SID_REGISTER_NAMES[C64_SID_REGISTER_COUNT] = {
	"FQ1L", "FQ1H", "PW1L", "PW1H", "CTL1", "AD1",  "SR1", "FQ2L", "FQ2H", "PW2L", "PW2H", "CTL2", "AD2",
	"SR2",  "FQ3L", "FQ3H", "PW3L", "PW3H", "CTL3", "AD3", "SR3",  "FCLO", "FCHI", "RESF", "MVOL",
};

static bool rect_eq(ld_rect a, ld_rect b)
{
	return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

static bool rect_empty(ld_rect r)
{
	return r.right <= r.left || r.bottom <= r.top;
}

static bool rect_contains(ld_rect r, ld_point pt)
{
	return pt.x >= r.left && pt.x < r.right && pt.y >= r.top && pt.y < r.bottom;
}

static ld_rect rect_offset(ld_rect r, int32_t dx, int32_t dy)
{
	return (ld_rect){r.left + dx, r.top + dy, r.right + dx, r.bottom + dy};
}

static ld_rect rect_inflate(ld_rect r, int32_t dx, int32_t dy)
{
	return (ld_rect){r.left - dx, r.top - dy, r.right + dx, r.bottom + dy};
}

static ld_rectf rect_to_dips(ld_rect r, float scale)
{
	const float s = scale > 0.0f ? scale : 1.0f;
	return (ld_rectf){(float)r.left / s, (float)r.top / s, (float)(r.right - r.left) / s,
	                  (float)(r.bottom - r.top) / s};
}

static bool part_eq(iw3_sid_part a, iw3_sid_part b)
{
	return a.kind == b.kind && a.index == b.index;
}

static ld_point register_cell(int32_t i, bool by_voice)
{
	if (!by_voice)
	{
		return (ld_point){i % IW3_SID_REG_COLUMNS, i / IW3_SID_REG_COLUMNS};
	}
	if (i < IW3_SID_VOICE_REG_COUNT * 3)
	{
		return (ld_point){i / IW3_SID_VOICE_REG_COUNT, i % IW3_SID_VOICE_REG_COUNT};
	}
	const int32_t rest = i - IW3_SID_VOICE_REG_COUNT * 3;
	return (ld_point){rest % IW3_SID_REG_VOICE_COLUMNS, IW3_SID_VOICE_REG_COUNT + rest / IW3_SID_REG_VOICE_COLUMNS};
}

typedef struct sid_voice_view
{
	uint16_t frequency;
	uint16_t pulse_width;
	uint8_t control;
	int32_t attack;
	int32_t decay;
	int32_t sustain;
	int32_t release;
	uint8_t envelope;
} sid_voice_view;

static sid_voice_view decode_voice(const c64_sid_frame_state* f, int32_t v)
{
	sid_voice_view vv;
	const uint8_t* r = f->regs + v * 7;
	vv.frequency = (uint16_t)((uint32_t)r[0] | ((uint32_t)r[1] << 8));
	vv.pulse_width = (uint16_t)(((uint32_t)r[2] | ((uint32_t)r[3] << 8)) & 0x0FFFu);
	vv.control = r[4];
	vv.attack = (int32_t)(r[5] >> 4);
	vv.decay = (int32_t)(r[5] & 0x0Fu);
	vv.sustain = (int32_t)(r[6] >> 4);
	vv.release = (int32_t)(r[6] & 0x0Fu);
	vv.envelope = f->envelope[v];
	return vv;
}

static void draw_trace(draw_recorder* rec, ld_rect r, const int32_t* ys, size_t count, int32_t thickness,
                       draw_color colour)
{
	if (count == 0 || colour.a <= 0.0f || rect_empty(r))
	{
		return;
	}
	const double col = (double)(r.right - r.left) / (double)count;
	for (size_t i = 0; i < count; ++i)
	{
		const int32_t y = ys[i];
		const int32_t prev = i > 0 ? ys[i - 1] : y;
		const int32_t left = r.left + iw3_round_i32((double)i * col);
		const int32_t right = iw3_max_i32(left + 1, r.left + iw3_round_i32((double)(i + 1) * col));
		const int32_t top = iw3_max_i32(r.top, iw3_min_i32(y, prev) - thickness / 2);
		const int32_t bottom = iw3_min_i32(r.bottom, iw3_max_i32(y, prev) + (thickness + 1) / 2);
		if (bottom > top)
		{
			draw_list_fill_rect(rec, (ld_rect){left, top, right, bottom}, colour);
		}
	}
}

static void draw_meter(draw_recorder* rec, ld_rect track, double fraction, int32_t inset, draw_color colour)
{
	if (rect_empty(track) || colour.a <= 0.0f)
	{
		return;
	}
	const ld_rect inner = rect_inflate(track, -inset, -inset);
	const int32_t w = iw3_round_i32((double)(inner.right - inner.left) * iw3_clamp_f64(fraction, 0.0, 1.0));
	if (w > 0)
	{
		draw_list_fill_rect(rec, (ld_rect){inner.left, inner.top, inner.left + w, inner.bottom}, colour);
	}
}

static void build_voice_shape(const sid_voice_view* v, ld_rect r, int32_t* ys, size_t columns)
{
	const int32_t mid = (r.top + r.bottom) / 2;
	const double amplitude = ((double)v->envelope / 255.0) * ((double)(r.bottom - r.top) / 2.0 - 3.0);
	const double duty = (double)v->pulse_width / 4096.0;

	for (size_t x = 0; x < columns; ++x)
	{
		const double phase = fmod((double)x / (double)columns * 2.0, 1.0);
		double level = 0.0;

		if ((v->control & 0x80u) != 0)
		{
			const uint32_t h = ((uint32_t)x + 1u) * UINT32_C(2654435761);
			level = (double)((h >> 8) & 0xFFFFu) / 32767.5 - 1.0;
		}
		else if ((v->control & 0x40u) != 0)
		{
			level = phase < duty ? 1.0 : -1.0;
		}
		else if ((v->control & 0x20u) != 0)
		{
			level = phase * 2.0 - 1.0;
		}
		else if ((v->control & 0x10u) != 0)
		{
			level = phase < 0.5 ? phase * 4.0 - 1.0 : 3.0 - phase * 4.0;
		}

		ys[x] = mid - iw3_round_i32(level * amplitude);
	}
}

static void build_scope_trace(const int16_t* samples, size_t count, ld_rect r, int32_t* ys, size_t columns)
{
	const int32_t mid = (r.top + r.bottom) / 2;
	size_t start = 0;

	for (size_t i = 1; i < count / 2; ++i)
	{
		if (samples[i - 1] < 0 && samples[i] >= 0)
		{
			start = i;
			break;
		}
	}

	const size_t visible = count > start ? iw3_min_size(IW3_SID_SCOPE_VISIBLE, count - start) : 0;
	const double half = (double)(r.bottom - r.top) / 2.0 - 4.0;

	for (size_t x = 0; x < columns; ++x)
	{
		double level = 0.0;
		if (visible > 0)
		{
			const size_t at = start + iw3_min_size(visible - 1, (x * visible) / columns);
			level = iw3_clamp_f64((double)samples[at] / 32768.0 * 2.5, -1.0, 1.0);
		}
		ys[x] = mid - iw3_round_i32(level * half);
	}
}

static int32_t sid_song_count(const iw3_sid_monitor_state* s)
{
	if (s->display != NULL && s->display->sid != NULL)
	{
		c64_sid_render* h = iw3_av_sid_render_handle(s->display->sid);
		if (h != NULL)
		{
			c64_sid_details d;
			memset(&d, 0, sizeof d);
			d = c64_sid_render_details(h);
			if (d.songs > 1u)
			{
				return (int32_t)d.songs;
			}
		}
	}
	return 1;
}

iw3_sid_monitor_geometry iw3_sid_layout_monitor(ld_rect bounds, double scale, int32_t songs, draw_text_cache* text,
                                                draw_font code_font, int32_t detail, int32_t button_text, bool controls,
                                                bool upright)
{
	const int32_t line_height = iw3_monitor_line_height(text, code_font);
	const int32_t lh = iw3_max_i32(line_height, iw3_px(10.0, scale));
	const int32_t pad = iw3_px((double)IW3_MONITOR_PANEL_PADDING, scale);
	const int32_t gap = iw3_px((double)IW3_MONITOR_PANEL_SPACING, scale);

	iw3_sid_monitor_geometry l;
	memset(&l, 0, sizeof l);
	l.compact = detail <= 0;
	l.controls = controls;

	const int32_t x0 = bounds.left;
	const int32_t x1 = bounds.right;
	int32_t y = bounds.top;
	l.panel = (ld_rect){x0, y, x1, y};

	/* Tune selector panel when songs > 1 and controls are enabled. */
	if (songs > 1 && controls)
	{
		const int32_t chip_w = iw3_max_i32(iw3_px(30.0, scale), lh * 2);
		const int32_t chip_h = lh + iw3_px(6.0, scale);
		const int32_t chip_gap = iw3_px(4.0, scale);
		char label_sample[32];
		snprintf(label_sample, sizeof label_sample, "Tune %" PRId32 " of %" PRId32, songs, songs);
		const int32_t measured_label = iw3_monitor_measure_text(text, code_font, DRAW_TEXT_SINGLE_LINE,
		                                                        dd_string_cstr(label_sample), 10000)
		                                   .width +
		                               iw3_px(8.0, scale);
		const int32_t label_w = iw3_max_i32(iw3_px(72.0, scale), measured_label);
		const int32_t top = y + pad;
		const int32_t chips_left = x0 + pad + label_w + chip_gap;
		const int32_t per_row = iw3_max_i32(1, (x1 - pad - chips_left + chip_gap) / (chip_w + chip_gap));
		const int32_t rows = (songs + per_row - 1) / per_row;

		l.tunes_label = (ld_rect){x0 + pad, top, x0 + pad + label_w, top + chip_h};

		if (rows <= 3 && songs <= IW3_SID_MAX_TUNE_CHIPS)
		{
			l.tune_chip_count = (size_t)songs;
			for (int32_t i = 0; i < songs; ++i)
			{
				const int32_t left = chips_left + (i % per_row) * (chip_w + chip_gap);
				const int32_t chip_top = top + (i / per_row) * (chip_h + chip_gap);
				l.tune_chips[i] = (ld_rect){left, chip_top, left + chip_w, chip_top + chip_h};
			}
			l.tunes = (ld_rect){x0, y, x1, top + rows * chip_h + (rows - 1) * chip_gap + pad};
		}
		else
		{
			l.previous_tune = (ld_rect){chips_left, top, chips_left + chip_w, top + chip_h};
			l.tune_counter = (ld_rect){l.previous_tune.right + chip_gap, top,
			                           l.previous_tune.right + chip_gap + iw3_px(96.0, scale), top + chip_h};
			l.next_tune = (ld_rect){l.tune_counter.right + chip_gap, top, l.tune_counter.right + chip_gap + chip_w,
			                        top + chip_h};
			l.tunes = (ld_rect){x0, y, x1, top + chip_h + pad};
		}
		y = l.tunes.bottom + gap;
	}

	const int32_t inner = x1 - x0;
	const int32_t min_voice_w = iw3_px(l.compact ? 150.0 : 190.0, scale);
	const int32_t cell_gap = iw3_px(4.0, scale);
	const int32_t cell_h = lh * 2 + iw3_px(8.0, scale);
	l.registers_by_voice = upright && detail >= 4;

	int32_t grid_w = 0;
	if (l.registers_by_voice)
	{
		int32_t widest = 0;
		for (int32_t i = 0; i < C64_SID_REGISTER_COUNT; ++i)
		{
			const int32_t w = iw3_monitor_measure_text(text, code_font, DRAW_TEXT_SINGLE_LINE,
			                                           iw3_cs(IW3_SID_REGISTER_NAMES[i]), 10000)
			                      .width;
			if (w > widest)
			{
				widest = w;
			}
		}
		const int32_t title_w =
			iw3_monitor_measure_text(text, code_font, DRAW_TEXT_SINGLE_LINE, iw3_cs("Register writes"), 10000).width;
		grid_w = pad * 2 + iw3_max_i32((widest + iw3_px(16.0, scale)) * IW3_SID_REG_VOICE_COLUMNS +
		                                   cell_gap * (IW3_SID_REG_VOICE_COLUMNS - 1),
		                               title_w);
	}

	const int32_t columns = upright ? 1 : iw3_clamp_i32((inner + gap) / (min_voice_w + gap), 1, 3);
	const int32_t voice_w = upright ? inner - (grid_w > 0 ? grid_w + gap : 0) : (inner - (columns - 1) * gap) / columns;
	const int32_t button_h = lh + iw3_px(4.0, scale);
	const int32_t button_w = iw3_max_i32(iw3_px(40.0, scale), button_text + iw3_px(12.0, scale));
	const int32_t gate_and_note = lh * 4 + iw3_px(20.0, scale);
	l.buttons_wrap = controls && gate_and_note + button_w * 2 + iw3_px(4.0, scale) > voice_w - pad * 2;
	const int32_t meter_rows = l.compact ? 2 : 3;
	const int32_t voice_h = pad * 2 + (lh + iw3_px(9.0, scale)) + (iw3_px(36.0, scale) + iw3_px(8.0, scale)) +
	                        meter_rows * (lh + iw3_px(6.0, scale)) + button_h +
	                        (l.buttons_wrap ? button_h + iw3_px(6.0, scale) : 0);

	/* Place the 3 voices. */
	int32_t voices_bottom = y;
	if (upright)
	{
		for (int32_t v = 0; v < 3; ++v)
		{
			const int32_t vt = y + v * (voice_h + gap);
			l.voices[v] = (ld_rect){x0, vt, x0 + voice_w, vt + voice_h};
		}
		voices_bottom = l.voices[2].bottom;
		if (l.registers_by_voice)
		{
			const int32_t reg_min_h = pad * 2 + lh + iw3_px(8.0, scale) + IW3_SID_REG_VOICE_ROWS * cell_h +
			                          (IW3_SID_REG_VOICE_ROWS - 1) * cell_gap;
			const int32_t reg_h = iw3_max_i32(voices_bottom - y, reg_min_h);
			l.registers = (ld_rect){x1 - grid_w, y, x1, y + reg_h};
			voices_bottom = iw3_max_i32(voices_bottom, l.registers.bottom);
		}
	}
	else
	{
		const int32_t rows_of_voices = (3 + columns - 1) / columns;
		for (int32_t v = 0; v < 3; ++v)
		{
			const int32_t col = v % columns;
			const int32_t row = v / columns;
			const int32_t vl = x0 + col * (voice_w + gap);
			const int32_t vt = y + row * (voice_h + gap);
			const int32_t vr = (col == columns - 1 || v == 2) && row == 0 && columns == 1 ? x1 : vl + voice_w;
			l.voices[v] = (ld_rect){vl, vt, vr, vt + voice_h};
		}
		voices_bottom = y + rows_of_voices * voice_h + (rows_of_voices - 1) * gap;
	}

	if (controls)
	{
		for (int32_t v = 0; v < 3; ++v)
		{
			const ld_rect vp = l.voices[v];
			if (l.buttons_wrap)
			{
				const int32_t half_w = (vp.right - vp.left - pad * 2 - iw3_px(4.0, scale)) / 2;
				l.mute[v] = (ld_rect){vp.left + pad, vp.bottom - pad - button_h, vp.left + pad + half_w,
				                      vp.bottom - pad};
				l.solo[v] = (ld_rect){vp.right - pad - half_w, l.mute[v].top, vp.right - pad, l.mute[v].bottom};
			}
			else
			{
				l.solo[v] = (ld_rect){vp.right - pad - button_w, vp.bottom - pad - button_h, vp.right - pad,
				                      vp.bottom - pad};
				l.mute[v] = rect_offset(l.solo[v], -(button_w + iw3_px(4.0, scale)), 0);
			}
		}
	}

	y = voices_bottom;

	/* Output, filter, and register grid. */
	const bool wide = !upright && inner >= iw3_px(560.0, scale) * 2 + gap;
	const bool beside_registers = wide && detail >= 4;
	const bool paired = wide && detail == 3;
	const int32_t out_h = pad * 2 + lh + iw3_px(8.0, scale) + iw3_px(90.0, scale);
	l.filter_wraps = inner < iw3_px(560.0, scale);
	const int32_t badge_row_h = l.filter_wraps ? lh + iw3_px(8.0, scale) + iw3_px(10.0, scale) : 0;
	const int32_t flt_h = pad * 2 + lh + iw3_px(8.0, scale) + (lh * 2 + iw3_px(18.0, scale)) + badge_row_h +
	                      iw3_px(36.0, scale);
	const int32_t reg_h = pad * 2 + lh + iw3_px(8.0, scale) + IW3_SID_REG_ROWS * cell_h +
	                      (IW3_SID_REG_ROWS - 1) * cell_gap;

	if (beside_registers)
	{
		y += gap;
		const int32_t left_w = (inner - gap) / 2;
		const int32_t right_x = x0 + left_w + gap;
		const int32_t stack_h = out_h + gap + flt_h;
		const int32_t row_h = iw3_max_i32(stack_h, reg_h);
		l.output = (ld_rect){x0, y, x0 + left_w, y + out_h};
		l.filter = (ld_rect){x0, l.output.bottom + gap, x0 + left_w, l.output.bottom + gap + flt_h};
		l.registers = (ld_rect){right_x, y, x1, y + row_h};
		y += row_h;
	}
	else if (paired)
	{
		y += gap;
		const int32_t left_w = (inner - gap) / 2;
		const int32_t row_h = iw3_max_i32(out_h, flt_h);
		l.output = (ld_rect){x0, y, x0 + left_w, y + row_h};
		l.filter = (ld_rect){x0 + left_w + gap, y, x1, y + row_h};
		y += row_h;
	}
	else
	{
		if (detail >= 2)
		{
			y += gap;
			l.output = (ld_rect){x0, y, x1, y + out_h};
			y += out_h;
		}
		if (detail >= 3)
		{
			y += gap;
			l.filter = (ld_rect){x0, y, x1, y + flt_h};
			y += flt_h;
		}
		if (detail >= 4 && !l.registers_by_voice)
		{
			y += gap;
			l.registers = (ld_rect){x0, y, x1, y + reg_h};
			y += reg_h;
		}
	}

	l.height = y - bounds.top;
	l.panel.bottom = l.panel.top + l.height;
	return l;
}

iw3_sid_monitor_geometry iw3_sid_fit_monitor(ld_rect bounds, double scale, int32_t songs, draw_text_cache* text,
                                             draw_font code_font, int32_t button_text, double* out_used_scale,
                                             bool controls, bool upright)
{
	const int32_t available = bounds.bottom - bounds.top;
	const double smallest = scale * 0.75;
	int32_t detail = 0;
	double used = smallest;

	for (int32_t d = 4; d >= 0; --d)
	{
		if (iw3_sid_layout_monitor(bounds, scale, songs, text, code_font, d, button_text, controls, upright).height <=
		    available)
		{
			detail = d;
			used = scale;
			break;
		}
		if (iw3_sid_layout_monitor(bounds, smallest, songs, text, code_font, d, button_text, controls, upright)
		        .height <= available)
		{
			double fits = smallest;
			double overflows = scale;
			for (int i = 0; i < 10; ++i)
			{
				const double mid = (fits + overflows) / 2.0;
				if (iw3_sid_layout_monitor(bounds, mid, songs, text, code_font, d, button_text, controls, upright)
				        .height <= available)
				{
					fits = mid;
				}
				else
				{
					overflows = mid;
				}
			}
			detail = d;
			used = fits;
			break;
		}
	}

	if (out_used_scale != NULL)
	{
		*out_used_scale = used;
	}
	return iw3_sid_layout_monitor(bounds, used, songs, text, code_font, detail, button_text, controls, upright);
}

iw3_sid_activity iw3_sid_register_activity(const c64_sid_frame_state* frames, size_t count)
{
	iw3_sid_activity result;
	memset(&result, 0, sizeof result);
	if (frames == NULL || count < 2)
	{
		return result;
	}

	for (size_t f = 1; f < count; ++f)
	{
		const float age = (float)(count - 1 - f);
		const float strength = 1.0f - age / (float)IW3_SID_ACTIVITY_FRAMES;
		if (strength <= 0.0f)
		{
			continue;
		}
		for (int32_t r = 0; r < C64_SID_REGISTER_COUNT; ++r)
		{
			if (frames[f].regs[r] != frames[f - 1].regs[r] && strength > result.values[r])
			{
				result.values[r] = strength;
			}
		}
	}
	return result;
}

void iw3_sid_monitor_init(iw3_sid_monitor_state* s, struct iw3_display_state* display, bool has_controls,
                          bool other_screen)
{
	memset(s, 0, sizeof *s);
	s->canvas.wants = UI_CANVAS_POINTER | UI_CANVAS_HOVER | UI_CANVAS_KEYS | UI_CANVAS_STEP | UI_CANVAS_SNAPSHOT;
	s->canvas.cursor = UI_CURSOR_ARROW;
	s->display = display;
	s->has_controls = has_controls;
	s->other_screen = other_screen;
	s->used_scale = 1.0;
	s->built_position = -1.0;
}

void iw3_sid_monitor_set_upright(iw3_sid_monitor_state* s, bool upright)
{
	if (s != NULL)
	{
		s->upright = upright;
	}
}

int32_t iw3_sid_monitor_measure_height(iw3_sid_monitor_state* s, draw_text_cache* text, float scale,
                                       int32_t width_limit)
{
	if (s == NULL)
	{
		return 0;
	}
	const int32_t songs = sid_song_count(s);
	s->measured_songs = songs;
	const draw_font code_font = iw3_monitor_font_code(text, scale);
	const int32_t mute_w = iw3_monitor_measure_text(text, code_font, DRAW_TEXT_SINGLE_LINE, iw3_cs("Mute"), 10000)
	                           .width;
	const int32_t solo_w = iw3_monitor_measure_text(text, code_font, DRAW_TEXT_SINGLE_LINE, iw3_cs("Solo"), 10000)
	                           .width;
	const int32_t button_text = iw3_max_i32(mute_w, solo_w);
	const ld_rect b = {0, 0, width_limit, 100000};
	const iw3_sid_monitor_geometry l = iw3_sid_layout_monitor(b, (double)scale, songs, text, code_font, 4, button_text,
	                                                          s->has_controls, s->upright);
	return l.height;
}

static void sid_update_layout(iw3_sid_monitor_state* s, draw_text_cache* text, ld_rect bounds, float scale, bool force)
{
	const draw_font code_font = iw3_monitor_font_code(text, scale);
	const int32_t line_height = iw3_monitor_line_height(text, code_font);
	const int32_t mute_w = iw3_monitor_measure_text(text, code_font, DRAW_TEXT_SINGLE_LINE, iw3_cs("Mute"), 10000)
	                           .width;
	const int32_t solo_w = iw3_monitor_measure_text(text, code_font, DRAW_TEXT_SINGLE_LINE, iw3_cs("Solo"), 10000)
	                           .width;
	const int32_t button_text = iw3_max_i32(mute_w, solo_w);
	const int32_t songs = sid_song_count(s);

	if (!force && rect_eq(s->layout_bounds, bounds) && s->layout_scale == (double)scale &&
	    s->layout_line_height == line_height && s->layout_button_width == button_text && s->layout_songs == songs &&
	    s->layout_upright == s->upright)
	{
		return;
	}

	s->drawn = iw3_sid_fit_monitor(bounds, (double)scale, songs, text, code_font, button_text, &s->used_scale,
	                               s->has_controls, s->upright);
	s->layout_bounds = bounds;
	s->layout_scale = (double)scale;
	s->layout_line_height = line_height;
	s->layout_button_width = button_text;
	s->layout_songs = songs;
	s->layout_upright = s->upright;
}

void iw3_sid_monitor_paint(iw3_sid_monitor_state* s, ui_view* view, const ui_paint_event* p)
{
	if (s == NULL || p == NULL || p->rec == NULL)
	{
		return;
	}

	if (s->display != NULL)
	{
		iw3_display_state_update_for_present(s->display, iw3_view_state_instance(), p->now);
	}

	const float scale = p->scale > 0.0f ? p->scale : 1.0f;
	sid_update_layout(s, p->text, p->pixels, scale, false);

	if (sid_song_count(s) != s->measured_songs)
	{
		s->measured_songs = sid_song_count(s);
		if (s->has_controls)
		{
			iw3_frame_invalidate_view(IW3_VIEW_INVALID_VIEW_LAYOUT);
		}
	}
	(void)view;

	iw3_monitor_colors colors;
	iw3_monitor_colors_resolve(iw3_ui_app() != NULL ? iw3_ui_app()->theme : NULL, &colors);

	const iw3_sid_monitor_geometry* l = &s->drawn;
	const double used_scale = s->used_scale > 0.0 ? s->used_scale : (double)scale;
	const draw_font code_font = iw3_monitor_font_code(p->text, (float)used_scale);
	const int32_t line_height = iw3_monitor_line_height(p->text, code_font);
	const int32_t lh = iw3_max_i32(line_height, iw3_px(10.0, used_scale));
	const int32_t pad = iw3_px((double)IW3_MONITOR_PANEL_PADDING, used_scale);
	const int32_t radius2 = iw3_px(2.0, used_scale);
	const int32_t radius3 = iw3_px(3.0, used_scale);
	const int32_t thickness = iw3_px(2.0, used_scale);
	const int32_t col_w = iw3_px(1.0, used_scale);
	const int32_t inset = iw3_px(1.0, used_scale);
	const draw_highlight_view no_hl = {NULL, 0};

	draw_list_clip_push(p->rec, p->pixels);

	/* Draw panel backgrounds. */
	if (!rect_empty(l->tunes))
	{
		iw3_monitor_draw_panel(p, l->tunes, &colors, 1.0f);
	}
	for (int32_t v = 0; v < 3; ++v)
	{
		iw3_monitor_draw_panel(p, l->voices[v], &colors, 1.0f);
	}
	if (!rect_empty(l->output))
	{
		iw3_monitor_draw_panel(p, l->output, &colors, 1.0f);
	}
	if (!rect_empty(l->filter))
	{
		iw3_monitor_draw_panel(p, l->filter, &colors, 1.0f);
	}
	if (!rect_empty(l->registers))
	{
		iw3_monitor_draw_panel(p, l->registers, &colors, 1.0f);
	}

	const iw3_av_sid_render* retained_sid = NULL;
	c64_sid_render* sid = (s->display != NULL && s->display->sid != NULL) ? iw3_av_sid_render_handle(s->display->sid)
	                                                                      : NULL;
	if (sid == NULL)
	{
		retained_sid = iw3_retro_current_sid();
		if (retained_sid != NULL)
		{
			sid = iw3_av_sid_render_handle(retained_sid);
		}
	}
	c64_sid_details details;
	memset(&details, 0, sizeof details);
	details.songs = 1;
	details.song = 1;
	if (sid != NULL)
	{
		details = c64_sid_render_details(sid);
	}
	if (retained_sid != NULL)
	{
		iw3_av_sid_render_release(retained_sid);
	}

	c64_sid_voice_mix mix;
	memset(&mix, 0, sizeof mix);
	mix.solo = -1;
	if (s->display != NULL)
	{
		mix = s->display->sid_mix;
	}

	const double position = s->display != NULL ? iw3_display_state_playback_position(s->display, p->now) : 0.0;
	c64_sid_frame_state frames[IW3_SID_ACTIVITY_FRAMES + 1];
	memset(frames, 0, sizeof frames);
	size_t frame_count = 0;
	if (sid != NULL)
	{
		frame_count = c64_sid_render_frames_before(sid, position,
		                                           (c64_sid_frame_slice){frames, sizeof frames / sizeof frames[0]});
	}
	c64_sid_frame_state state;
	memset(&state, 0, sizeof state);
	if (frame_count > 0)
	{
		state = frames[frame_count - 1];
	}
	else if (sid != NULL)
	{
		(void)c64_sid_render_frame_at(sid, position, &state);
	}

	s->text_state = state;
	s->text_time = p->now;
	s->built_position = position;

	/* Tune selector. */
	if (!rect_empty(l->tunes))
	{
		char tbuf[48];
		snprintf(tbuf, sizeof tbuf, "Tune %" PRIu32 " of %" PRIu32, details.song, details.songs);
		iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE, dd_string_cstr(tbuf), l->tunes_label,
		                      colors.text_muted, no_hl);

		for (size_t i = 0; i < l->tune_chip_count; ++i)
		{
			const bool current = (uint32_t)(i + 1) == details.song;
			const bool hot = part_eq(s->hot, (iw3_sid_part){IW3_SID_PART_TUNE_CHIP, (int32_t)i});
			char num[32];
			snprintf(num, sizeof num, "%zu", i + 1);
			const draw_color fill = current ? colors.accent : iw3_monitor_shade_color(colors.raised, hot ? 1.8f : 1.0f);
			draw_list_fill_rounded_rect(p->rec, l->tune_chips[i], radius3, fill);
			iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE_CENTRE, dd_string_cstr(num), l->tune_chips[i],
			                      current ? colors.on_badge : colors.text_muted, no_hl);
		}

		if (!rect_empty(l->tune_counter))
		{
			const bool hot_prev = s->hot.kind == IW3_SID_PART_PREV_TUNE;
			const bool hot_next = s->hot.kind == IW3_SID_PART_NEXT_TUNE;
			draw_list_fill_rounded_rect(p->rec, l->previous_tune, radius3,
			                            iw3_monitor_shade_color(colors.raised, hot_prev ? 1.8f : 1.0f));
			iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE_CENTRE, iw3_cs("<"), l->previous_tune,
			                      colors.text_muted, no_hl);
			draw_list_fill_rounded_rect(p->rec, l->next_tune, radius3,
			                            iw3_monitor_shade_color(colors.raised, hot_next ? 1.8f : 1.0f));
			iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE_CENTRE, iw3_cs(">"), l->next_tune,
			                      colors.text_muted, no_hl);

			char counter[32];
			snprintf(counter, sizeof counter, "%" PRIu32 " / %" PRIu32, details.song, details.songs);
			iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE_CENTRE, dd_string_cstr(counter), l->tune_counter,
			                      colors.text, no_hl);
		}
	}

	/* Voices 1..3. */
	for (int32_t v = 0; v < 3; ++v)
	{
		const ld_rect r = l->voices[v];
		const sid_voice_view voice = decode_voice(&state, v);
		const bool gate = (voice.control & 0x01u) != 0;
		const float a = c64_sid_voice_is_silent(mix, (uint32_t)v) ? IW3_SID_SILENCED_ALPHA : 1.0f;
		const int32_t x0 = r.left + pad;
		const int32_t x1 = r.right - pad;
		int32_t y = r.top + pad;

		c64_sid_label wave;
		memset(&wave, 0, sizeof wave);
		wave = c64_sid_waveform_name(voice.control);
		const dd_string wave_str = dd_string_cstr(wave.text);
		const int32_t wave_w = iw3_monitor_measure_text(p->text, code_font, DRAW_TEXT_SINGLE_LINE, wave_str, 10000)
		                           .width +
		                       iw3_px(12.0, used_scale);

		char vtitle[32];
		snprintf(vtitle, sizeof vtitle, "Voice %" PRId32, v + 1);
		iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE, dd_string_cstr(vtitle),
		                      (ld_rect){x0, y, x1 - wave_w, y + lh}, draw_color_with_alpha(colors.text, a), no_hl);

		const ld_rect wave_r = {x1 - wave_w, y - iw3_px(2.0, used_scale), x1, y + lh + iw3_px(2.0, used_scale)};
		draw_list_fill_rounded_rect(p->rec, wave_r, radius3, draw_color_with_alpha(colors.information, a));
		iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE_CENTRE, wave_str, wave_r,
		                      draw_color_with_alpha(colors.on_badge, a), no_hl);

		y += lh + iw3_px(6.0, used_scale);
		draw_list_fill_rect(p->rec, (ld_rect){x0, y, x1, y + 1}, iw3_monitor_shade_color(colors.line, a));
		y += iw3_px(3.0, used_scale);

		const ld_rect shape_r = {x0, y, x1, y + iw3_px(36.0, used_scale)};
		if (sid != NULL && !rect_empty(shape_r) && p->scratch != NULL)
		{
			const size_t cols = (size_t)iw3_max_i32(1, (shape_r.right - shape_r.left) / col_w);
			int32_t* ys = (int32_t*)dd_arena_alloc(p->scratch, cols * sizeof(int32_t), 4);
			if (ys != NULL)
			{
				build_voice_shape(&voice, shape_r, ys, cols);
				const draw_color trace_col = draw_color_with_alpha(gate ? colors.accent_light : colors.text_faint, a);
				draw_trace(p->rec, shape_r, ys, cols, thickness, trace_col);
			}
		}
		y = shape_r.bottom + iw3_px(8.0, used_scale);

		/* FREQ and ENV meter rows. */
		const int32_t label_w = iw3_px(40.0, used_scale);
		const int32_t value_w = iw3_px(50.0, used_scale);
		const int32_t bar_h = iw3_px(12.0, used_scale);

		for (int32_t m = 0; m < 2; ++m)
		{
			const char* mlabel = m == 0 ? "FREQ" : "ENV";
			const int32_t mval = m == 0 ? (int32_t)voice.frequency : (int32_t)voice.envelope;
			const double mfrac = m == 0 ? (double)voice.frequency / 65535.0 : (double)voice.envelope / 255.0;
			const draw_color mcol = draw_color_with_alpha(m == 0 ? colors.accent : colors.green, a);

			iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE, iw3_cs(mlabel),
			                      (ld_rect){x0, y, x0 + label_w, y + lh}, draw_color_with_alpha(colors.text_muted, a),
			                      no_hl);
			const int32_t bar_top = y + (lh - bar_h) / 2;
			const ld_rect track = {x0 + label_w, bar_top, x1 - value_w, bar_top + bar_h};
			draw_list_fill_rounded_rect(p->rec, track, radius2, iw3_monitor_shade_color(colors.raised, a));
			if (sid != NULL)
			{
				draw_meter(p->rec, track, mfrac, inset, mcol);
			}

			char vbuf[16];
			snprintf(vbuf, sizeof vbuf, "%" PRId32, mval);
			iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE_FAR, dd_string_cstr(vbuf),
			                      (ld_rect){x1 - value_w, y, x1, y + lh}, draw_color_with_alpha(colors.text, a), no_hl);
			y += lh + iw3_px(6.0, used_scale);
		}

		/* ADSR row. */
		if (!l->compact)
		{
			const char* adsr_names[4] = {"A:", "D:", "S:", "R:"};
			const int32_t adsr_vals[4] = {voice.attack, voice.decay, voice.sustain, voice.release};
			int32_t ax = x0;
			for (int32_t k = 0; k < 4; ++k)
			{
				char num[16];
				snprintf(num, sizeof num, "%" PRId32, adsr_vals[k]);
				const dd_string ns = iw3_cs(adsr_names[k]);
				const dd_string vs = dd_string_cstr(num);
				const int32_t nw = iw3_monitor_measure_text(p->text, code_font, DRAW_TEXT_SINGLE_LINE, ns, 10000).width;
				const int32_t vw = iw3_monitor_measure_text(p->text, code_font, DRAW_TEXT_SINGLE_LINE, vs, 10000).width;
				iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE, ns, (ld_rect){ax, y, ax + nw, y + lh},
				                      draw_color_with_alpha(colors.text_muted, a), no_hl);
				iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE, vs,
				                      (ld_rect){ax + nw, y, ax + nw + vw, y + lh},
				                      draw_color_with_alpha(colors.text, a), no_hl);
				ax += nw + vw + iw3_px(12.0, used_scale);
			}
			y += lh + iw3_px(6.0, used_scale);
		}

		/* Gate, Note, Mute, Solo. */
		{
			const bool inline_buttons = l->controls && !l->buttons_wrap;
			const int32_t row_top = inline_buttons ? l->mute[v].top : y;
			const int32_t row_bottom = row_top + lh + iw3_px(4.0, used_scale);
			const int32_t note_right = inline_buttons ? l->mute[v].left : x1;
			const int32_t gate_w =
				iw3_monitor_measure_text(p->text, code_font, DRAW_TEXT_SINGLE_LINE, iw3_cs("GATE"), 10000).width +
				iw3_px(10.0, used_scale);

			const ld_rect gate_r = {x0, row_top, x0 + gate_w, row_bottom};
			const bool gate_on = sid != NULL && gate;
			draw_list_fill_rounded_rect(p->rec, gate_r, radius3, iw3_monitor_shade_color(colors.raised, a));
			if (gate_on)
			{
				draw_list_fill_rect(p->rec, rect_inflate(gate_r, -inset, -inset),
				                    draw_color_with_alpha(colors.green, a));
			}
			iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE_CENTRE, iw3_cs("GATE"), gate_r,
			                      draw_color_with_alpha(gate_on ? colors.on_badge : colors.text, a), no_hl);

			c64_sid_label note;
			memset(&note, 0, sizeof note);
			if (sid != NULL)
			{
				note = c64_sid_note_name(voice.frequency, details.clock_hz);
			}
			const dd_string note_s = note.text[0] == '\0' ? iw3_cs("-") : dd_string_cstr(note.text);
			iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE, note_s,
			                      (ld_rect){gate_r.right + iw3_px(8.0, used_scale), row_top, note_right, row_bottom},
			                      draw_color_with_alpha(colors.text, a), no_hl);

			if (l->controls)
			{
				const bool muted = mix.muted[v];
				const bool soloed = mix.solo == v;
				const bool hot_m = part_eq(s->hot, (iw3_sid_part){IW3_SID_PART_MUTE, v});
				const bool hot_s = part_eq(s->hot, (iw3_sid_part){IW3_SID_PART_SOLO, v});
				draw_list_fill_rounded_rect(p->rec, l->mute[v], radius3,
				                            muted ? colors.red
				                                  : iw3_monitor_shade_color(colors.raised, hot_m ? 1.8f : 1.0f));
				iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE_CENTRE, iw3_cs("Mute"), l->mute[v],
				                      muted ? colors.on_badge : colors.text_muted, no_hl);

				draw_list_fill_rounded_rect(p->rec, l->solo[v], radius3,
				                            soloed ? colors.orange
				                                   : iw3_monitor_shade_color(colors.raised, hot_s ? 1.8f : 1.0f));
				iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE_CENTRE, iw3_cs("Solo"), l->solo[v],
				                      soloed ? colors.on_badge : colors.text_muted, no_hl);
			}
		}
	}

	/* Output scope. */
	if (!rect_empty(l->output))
	{
		const ld_rect r = l->output;
		iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE_CENTRE, iw3_cs("Output"),
		                      (ld_rect){r.left, r.top + pad, r.right, r.top + pad + lh}, colors.text_muted, no_hl);
		const ld_rect scope = {r.left + pad, r.top + pad + lh + iw3_px(8.0, used_scale), r.right - pad, r.bottom - pad};
		const int32_t mid = (scope.top + scope.bottom) / 2;
		draw_list_fill_rect(p->rec, (ld_rect){scope.left, mid, scope.right, mid + 1},
		                    iw3_monitor_shade_color(colors.line, 1.0f));

		if (sid != NULL && !rect_empty(scope) && p->scratch != NULL)
		{
			int16_t samples[IW3_SID_SCOPE_WINDOW];
			const size_t scount = c64_sid_render_samples_before(sid, position,
			                                                    dd_slice_i16_make(samples, IW3_SID_SCOPE_WINDOW));
			if (scount > 0)
			{
				const size_t cols = (size_t)iw3_max_i32(1, (scope.right - scope.left) / col_w);
				int32_t* ys = (int32_t*)dd_arena_alloc(p->scratch, cols * sizeof(int32_t), 4);
				if (ys != NULL)
				{
					build_scope_trace(samples, scount, scope, ys, cols);
					draw_trace(p->rec, scope, ys, cols, thickness, colors.accent_light);
				}
			}
		}
	}

	/* Filter and volume. */
	if (!rect_empty(l->filter))
	{
		const ld_rect r = l->filter;
		const uint8_t* regs = state.regs;
		const int32_t cutoff = (int32_t)((((uint32_t)regs[0x16] << 3) | ((uint32_t)regs[0x15] & 0x07u)) & 0x7FFu);
		const int32_t resonance = (int32_t)(regs[0x17] >> 4);
		const uint8_t routing = regs[0x17];
		const uint8_t mode = regs[0x18];
		const int32_t volume = (int32_t)(mode & 0x0Fu);

		int32_t y = r.top + pad;
		iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE_CENTRE, iw3_cs("Filter"),
		                      (ld_rect){r.left, y, r.right, y + lh}, colors.text_muted, no_hl);
		y += lh + iw3_px(8.0, used_scale);

		const int32_t x0 = r.left + pad;
		const int32_t x1 = r.right - pad;
		const int32_t column_gap = iw3_px(24.0, used_scale);
		const int32_t badge_gap = iw3_px(6.0, used_scale);
		const int32_t badge_w =
			iw3_max_i32(iw3_px(30.0, used_scale),
		                iw3_monitor_measure_text(p->text, code_font, DRAW_TEXT_SINGLE_LINE, iw3_cs("V3"), 10000).width +
		                    iw3_px(14.0, used_scale));
		const int32_t badges_w = badge_w * 6 + badge_gap * 4 + column_gap;
		const int32_t bars_w = l->filter_wraps
		                           ? (x1 - x0 - column_gap) / 2
		                           : iw3_max_i32(iw3_px(60.0, used_scale), (x1 - x0 - badges_w - column_gap * 2) / 2);

		for (int32_t p_idx = 0; p_idx < 2; ++p_idx)
		{
			const int32_t left = p_idx == 0 ? x0 : x0 + bars_w + column_gap;
			const int32_t right = left + bars_w;
			const char* pname = p_idx == 0 ? "CUTOFF" : "RES";
			const int32_t pval = p_idx == 0 ? cutoff : resonance;
			const double pfrac = p_idx == 0 ? (double)cutoff / 2047.0 : (double)resonance / 15.0;

			iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE, iw3_cs(pname), (ld_rect){left, y, right, y + lh},
			                      colors.text_muted, no_hl);
			const ld_rect track = {left, y + lh + iw3_px(4.0, used_scale), right, y + lh + iw3_px(14.0, used_scale)};
			draw_list_fill_rounded_rect(p->rec, track, radius2, iw3_monitor_shade_color(colors.raised, 1.0f));
			if (sid != NULL)
			{
				draw_meter(p->rec, track, pfrac, inset, colors.accent);
			}

			char vbuf[16];
			snprintf(vbuf, sizeof vbuf, "%" PRId32, pval);
			iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE, dd_string_cstr(vbuf),
			                      (ld_rect){left, y + lh + iw3_px(18.0, used_scale), right,
			                                y + lh * 2 + iw3_px(18.0, used_scale)},
			                      colors.text, no_hl);
		}

		int32_t bx = l->filter_wraps ? x0 : x0 + (bars_w + column_gap) * 2;
		const int32_t badge_top = l->filter_wraps ? y + lh * 2 + iw3_px(18.0, used_scale) + iw3_px(10.0, used_scale)
		                                          : y + iw3_px(8.0, used_scale);
		const char* const lamp_names[6] = {"LP", "BP", "HP", "V1", "V2", "V3"};
		const bool lit[6] = {(mode & 0x10u) != 0,    (mode & 0x20u) != 0,    (mode & 0x40u) != 0,
		                     (routing & 0x01u) != 0, (routing & 0x02u) != 0, (routing & 0x04u) != 0};

		for (int32_t i = 0; i < 6; ++i)
		{
			if (i == 3)
			{
				bx += column_gap - badge_gap;
			}
			const ld_rect lamp_r = {bx, badge_top, bx + badge_w, badge_top + lh + iw3_px(8.0, used_scale)};
			const bool is_lit = sid != NULL && lit[i];
			draw_list_fill_rounded_rect(p->rec, lamp_r, radius3, iw3_monitor_shade_color(colors.raised, 1.0f));
			if (is_lit)
			{
				draw_list_fill_rect(p->rec, rect_inflate(lamp_r, -inset, -inset), colors.accent);
			}
			iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE_CENTRE, iw3_cs(lamp_names[i]), lamp_r,
			                      is_lit ? colors.on_badge : colors.text, no_hl);
			bx += badge_w + badge_gap;
		}

		y += lh * 2 + iw3_px(18.0, used_scale) + iw3_px(6.0, used_scale);
		if (l->filter_wraps)
		{
			y += lh + iw3_px(8.0, used_scale) + iw3_px(10.0, used_scale);
		}
		draw_list_fill_rect(p->rec, (ld_rect){x0, y, x1, y + 1}, iw3_monitor_shade_color(colors.line, 1.0f));
		y += iw3_px(6.0, used_scale);

		const int32_t label_w = iw3_max_i32(
			iw3_px(80.0, used_scale),
			iw3_monitor_measure_text(p->text, code_font, DRAW_TEXT_SINGLE_LINE, iw3_cs("Volume"), 10000).width +
				iw3_px(12.0, used_scale));
		iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE, iw3_cs("Volume"),
		                      (ld_rect){x0, y, x0 + label_w, y + iw3_px(24.0, used_scale)}, colors.text_muted, no_hl);
		const int32_t bars_left = x0 + label_w;
		const int32_t step_gap = iw3_px(3.0, used_scale);
		const int32_t step_w = iw3_max_i32(1, (x1 - bars_left - step_gap * 14) / 15);

		for (int32_t i = 0; i < 15; ++i)
		{
			const int32_t left = bars_left + i * (step_w + step_gap);
			const ld_rect step_r = {left, y + iw3_px(2.0, used_scale), left + step_w, y + iw3_px(22.0, used_scale)};
			draw_list_fill_rounded_rect(p->rec, step_r, radius2, iw3_monitor_shade_color(colors.raised, 1.0f));
			if (sid != NULL && i < volume)
			{
				const draw_color step_col = i < 5 ? colors.green : (i < 10 ? colors.orange : colors.red);
				draw_list_fill_rect(p->rec, rect_inflate(step_r, -inset, -inset), step_col);
			}
		}
	}

	/* Register writes grid. */
	if (!rect_empty(l->registers))
	{
		const ld_rect r = l->registers;
		int32_t y = r.top + pad;
		iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE_CENTRE, iw3_cs("Register writes"),
		                      (ld_rect){r.left, y, r.right, y + lh}, colors.text_muted, no_hl);
		y += lh + iw3_px(8.0, used_scale);

		const int32_t x0 = r.left + pad;
		const int32_t x1 = r.right - pad;
		const int32_t cell_gap = iw3_px(4.0, used_scale);
		const bool by_voice = l->registers_by_voice;
		const int32_t grid_cols = by_voice ? IW3_SID_REG_VOICE_COLUMNS : IW3_SID_REG_COLUMNS;
		const int32_t grid_rows = by_voice ? IW3_SID_REG_VOICE_ROWS : IW3_SID_REG_ROWS;
		const int32_t cell_w = iw3_max_i32(1, (x1 - x0 - cell_gap * (grid_cols - 1)) / grid_cols);
		const int32_t cell_h = iw3_max_i32(lh * 2 + iw3_px(8.0, used_scale),
		                                   (r.bottom - pad - y - cell_gap * (grid_rows - 1)) / grid_rows);
		const iw3_sid_activity activity = iw3_sid_register_activity(frames, frame_count);

		for (int32_t i = 0; i < C64_SID_REGISTER_COUNT; ++i)
		{
			const ld_point at = register_cell(i, by_voice);
			const int32_t left = x0 + at.x * (cell_w + cell_gap);
			const int32_t top = y + at.y * (cell_h + cell_gap);
			const ld_rect cell = {left, top, left + cell_w, top + cell_h};

			draw_list_fill_rounded_rect(p->rec, cell, radius2, iw3_monitor_shade_color(colors.raised, 1.0f));
			if (activity.values[i] > 0.0f)
			{
				draw_list_fill_rect(p->rec, rect_inflate(cell, -inset, -inset),
				                    draw_color_with_alpha(colors.accent, activity.values[i]));
			}

			const bool bright = activity.values[i] > 0.55f;
			const int32_t name_top = cell.top + iw3_px(4.0, used_scale);
			iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE_CENTRE, iw3_cs(IW3_SID_REGISTER_NAMES[i]),
			                      (ld_rect){cell.left, name_top, cell.right, name_top + lh},
			                      bright ? colors.on_badge : colors.text_muted, no_hl);

			char hbuf[8];
			snprintf(hbuf, sizeof hbuf, "%02X", (uint32_t)state.regs[i]);
			iw3_monitor_draw_text(p, code_font, DRAW_TEXT_SINGLE_LINE_CENTRE, dd_string_cstr(hbuf),
			                      (ld_rect){cell.left, name_top + lh, cell.right,
			                                cell.bottom - iw3_px(4.0, used_scale)},
			                      bright ? colors.on_badge : colors.text, no_hl);
		}
	}

	draw_list_clip_pop(p->rec);
}

static iw3_sid_part sid_part_at(const iw3_sid_monitor_state* s, ld_point pt)
{
	iw3_sid_part none = {IW3_SID_PART_NONE, 0};
	if (!s->has_controls)
	{
		return none;
	}
	const iw3_sid_monitor_geometry* l = &s->drawn;
	for (size_t i = 0; i < l->tune_chip_count; ++i)
	{
		if (rect_contains(l->tune_chips[i], pt))
		{
			return (iw3_sid_part){IW3_SID_PART_TUNE_CHIP, (int32_t)i};
		}
	}
	if (!rect_empty(l->previous_tune) && rect_contains(l->previous_tune, pt))
	{
		return (iw3_sid_part){IW3_SID_PART_PREV_TUNE, 0};
	}
	if (!rect_empty(l->next_tune) && rect_contains(l->next_tune, pt))
	{
		return (iw3_sid_part){IW3_SID_PART_NEXT_TUNE, 0};
	}
	for (int32_t v = 0; v < 3; ++v)
	{
		if (!rect_empty(l->mute[v]) && rect_contains(l->mute[v], pt))
		{
			return (iw3_sid_part){IW3_SID_PART_MUTE, v};
		}
		if (!rect_empty(l->solo[v]) && rect_contains(l->solo[v], pt))
		{
			return (iw3_sid_part){IW3_SID_PART_SOLO, v};
		}
	}
	return none;
}

static void sid_invoke_part(iw3_sid_monitor_state* s, ui_view* view, iw3_sid_part part)
{
	if (s->display == NULL)
	{
		return;
	}
	switch (part.kind)
	{
	case IW3_SID_PART_NONE: iw3_frame_invoke(IW3_CMD_PLAY); break;
	case IW3_SID_PART_TUNE_CHIP: iw3_view_state_select_sid_song(iw3_view_state_instance(), part.index + 1); break;
	case IW3_SID_PART_PREV_TUNE:
	case IW3_SID_PART_NEXT_TUNE:
		if (s->display->sid != NULL)
		{
			c64_sid_render* h = iw3_av_sid_render_handle(s->display->sid);
			if (h != NULL)
			{
				c64_sid_details d;
				memset(&d, 0, sizeof d);
				d = c64_sid_render_details(h);
				if (d.songs > 1u)
				{
					int32_t song = (int32_t)d.song;
					if (part.kind == IW3_SID_PART_PREV_TUNE)
					{
						song = d.song > 1u ? (int32_t)d.song - 1 : (int32_t)d.songs;
					}
					else
					{
						song = d.song < d.songs ? (int32_t)d.song + 1 : 1;
					}
					iw3_view_state_select_sid_song(iw3_view_state_instance(), song);
				}
			}
		}
		break;
	case IW3_SID_PART_MUTE:
	{
		c64_sid_voice_mix mix = s->display->sid_mix;
		mix.muted[part.index] = !mix.muted[part.index];
		iw3_view_state_mix_sid_voices(iw3_view_state_instance(), &mix);
		break;
	}
	case IW3_SID_PART_SOLO:
	{
		c64_sid_voice_mix mix = s->display->sid_mix;
		mix.solo = mix.solo == part.index ? -1 : part.index;
		iw3_view_state_mix_sid_voices(iw3_view_state_instance(), &mix);
		break;
	}
	}
	if (view != NULL && s->canvas.control.row != 0)
	{
		s->canvas.updates += 1;
		ui_update(view, s->canvas.control.row);
	}
}

uint32_t iw3_sid_monitor_pointer(iw3_sid_monitor_state* s, ui_view* view, const ui_input* in)
{
	if (s == NULL || in == NULL || s->other_screen || !s->has_controls)
	{
		return UI_DEFAULT;
	}
	const float scale = (view != NULL && view->scale > 0.0f) ? view->scale : 1.0f;
	const ld_point pt = {s->layout_bounds.left + iw3_round_i32((double)in->at.x * (double)scale),
	                     s->layout_bounds.top + iw3_round_i32((double)in->at.y * (double)scale)};

	if (in->kind == (uint16_t)UI_IN_POINTER_LEAVE)
	{
		s->hot = (iw3_sid_part){IW3_SID_PART_NONE, 0};
		s->tracked = (iw3_sid_part){IW3_SID_PART_NONE, 0};
		s->pressed = false;
		s->canvas.cursor = UI_CURSOR_ARROW;
		if (view != NULL && s->canvas.control.row != 0)
		{
			s->canvas.updates += 1;
			ui_update(view, s->canvas.control.row);
		}
		return UI_DONE;
	}
	if (in->kind == (uint16_t)UI_IN_POINTER_MOVE)
	{
		const iw3_sid_part under = sid_part_at(s, pt);
		const bool changed = !part_eq(under, s->hot);
		s->hot = under;
		s->canvas.cursor = under.kind != IW3_SID_PART_NONE ? UI_CURSOR_LINK : UI_CURSOR_ARROW;
		if (changed && view != NULL && s->canvas.control.row != 0)
		{
			s->canvas.updates += 1;
			ui_update(view, s->canvas.control.row);
		}
		return UI_DONE;
	}
	if (in->kind == (uint16_t)UI_IN_POINTER_DOWN && in->button == (uint16_t)UI_POINTER_LEFT)
	{
		s->tracked = sid_part_at(s, pt);
		s->pressed = true;
		return UI_DONE;
	}
	if (in->kind == (uint16_t)UI_IN_POINTER_UP && in->button == (uint16_t)UI_POINTER_LEFT)
	{
		const bool was_pressed = s->pressed;
		const iw3_sid_part tracked = s->tracked;
		s->pressed = false;
		s->tracked = (iw3_sid_part){IW3_SID_PART_NONE, 0};
		if (was_pressed)
		{
			const iw3_sid_part under = sid_part_at(s, pt);
			if (part_eq(under, tracked))
			{
				sid_invoke_part(s, view, under);
			}
		}
		return UI_DONE;
	}
	return UI_DEFAULT;
}

uint32_t iw3_sid_monitor_key(iw3_sid_monitor_state* s, ui_view* view, const ui_input* in)
{
	if (s == NULL || in == NULL || !s->has_controls)
	{
		return UI_DEFAULT;
	}
	if (in->kind == (uint16_t)UI_IN_KEY_DOWN && in->key == ' ')
	{
		iw3_frame_invoke(IW3_CMD_PLAY);
		if (view != NULL && s->canvas.control.row != 0)
		{
			ui_update(view, s->canvas.control.row);
		}
		return UI_DONE;
	}
	return UI_DEFAULT;
}

uint32_t iw3_sid_monitor_step(iw3_sid_monitor_state* s, ui_view* view, const ui_step* step)
{
	if (s == NULL || view == NULL || step == NULL || s->display == NULL || s->display->sid == NULL)
	{
		return UI_DEFAULT;
	}

	c64_sid_render* sid = iw3_av_sid_render_handle(s->display->sid);
	if (sid == NULL)
	{
		return UI_DEFAULT;
	}

	const double pos = iw3_display_state_playback_position(s->display, step->now);
	bool redraw = pos != s->built_position;

	if (!redraw && step->now - s->text_time >= IW3_SID_TEXT_REFRESH_SECONDS)
	{
		c64_sid_frame_state now;
		memset(&now, 0, sizeof now);
		if (c64_sid_render_frame_at(sid, pos, &now))
		{
			if (memcmp(now.regs, s->text_state.regs, sizeof now.regs) != 0 ||
			    memcmp(now.envelope, s->text_state.envelope, sizeof now.envelope) != 0)
			{
				redraw = true;
			}
		}
	}

	if (redraw && s->canvas.control.row != 0)
	{
		s->canvas.updates += 1;
		ui_update(view, s->canvas.control.row);
		return UI_DONE;
	}
	return UI_DEFAULT;
}

uint32_t iw3_sid_monitor_snapshot(const iw3_sid_monitor_state* s, ui_reply* reply)
{
	if (s == NULL || reply == NULL)
	{
		return UI_DEFAULT;
	}
	const float scale = s->layout_scale > 0.0 ? (float)s->layout_scale : 1.0f;
	const iw3_sid_monitor_geometry* l = &s->drawn;
	c64_sid_voice_mix mix;
	memset(&mix, 0, sizeof mix);
	mix.solo = -1;
	if (s->display != NULL)
	{
		mix = s->display->sid_mix;
	}

	uint32_t next_idx = 0;
	uint64_t next_key = 1;

	const iw3_av_sid_render* retained_sid = NULL;
	c64_sid_render* sid = (s->display != NULL && s->display->sid != NULL) ? iw3_av_sid_render_handle(s->display->sid)
	                                                                      : NULL;
	if (sid == NULL)
	{
		retained_sid = iw3_retro_current_sid();
		if (retained_sid != NULL)
		{
			sid = iw3_av_sid_render_handle(retained_sid);
		}
	}
	if (sid != NULL)
	{
		const c64_sid_details details = c64_sid_render_details(sid);
		if (details.title[0] != '\0')
		{
			ui_access_node tn;
			memset(&tn, 0, sizeof tn);
			tn.key = next_key++;
			tn.name = iw3_cs(details.title);
			tn.role = UI_ROLE_TEXT;
			tn.parent = UINT32_MAX;
			(void)ui_reply_node(reply, &tn);
			next_idx++;
		}
		{
			ui_access_node cn;
			memset(&cn, 0, sizeof cn);
			cn.key = next_key++;
			cn.name = iw3_cs(details.chip_8580 ? "MOS 8580" : "MOS 6581");
			cn.role = UI_ROLE_TEXT;
			cn.parent = UINT32_MAX;
			(void)ui_reply_node(reply, &cn);
			next_idx++;
		}
		{
			char tbuf[48];
			snprintf(tbuf, sizeof tbuf, "Tune %" PRIu32 " of %" PRIu32, details.song, details.songs);
			ui_access_node ln;
			memset(&ln, 0, sizeof ln);
			ln.key = next_key++;
			ln.name = dd_string_cstr(tbuf);
			ln.bounds = rect_to_dips(l->tunes_label, scale);
			ln.role = UI_ROLE_TEXT;
			ln.parent = UINT32_MAX;
			(void)ui_reply_node(reply, &ln);
			next_idx++;
		}
	}
	if (retained_sid != NULL)
	{
		iw3_av_sid_render_release(retained_sid);
	}

	/* Tune chips or prev/next. */
	for (size_t i = 0; i < l->tune_chip_count; ++i)
	{
		char name[32];
		snprintf(name, sizeof name, "Tune %zu", i + 1);
		ui_access_node n;
		memset(&n, 0, sizeof n);
		n.key = next_key++;
		n.name = dd_string_cstr(name);
		n.bounds = rect_to_dips(l->tune_chips[i], scale);
		n.role = UI_ROLE_BUTTON;
		n.parent = UINT32_MAX;
		(void)ui_reply_node(reply, &n);
		next_idx++;
	}
	if (!rect_empty(l->previous_tune))
	{
		ui_access_node n;
		memset(&n, 0, sizeof n);
		n.key = next_key++;
		n.name = iw3_cs("Previous tune");
		n.bounds = rect_to_dips(l->previous_tune, scale);
		n.role = UI_ROLE_BUTTON;
		n.parent = UINT32_MAX;
		(void)ui_reply_node(reply, &n);
		next_idx++;
	}
	if (!rect_empty(l->next_tune))
	{
		ui_access_node n;
		memset(&n, 0, sizeof n);
		n.key = next_key++;
		n.name = iw3_cs("Next tune");
		n.bounds = rect_to_dips(l->next_tune, scale);
		n.role = UI_ROLE_BUTTON;
		n.parent = UINT32_MAX;
		(void)ui_reply_node(reply, &n);
		next_idx++;
	}

	/* Voices and their mute/solo buttons. */
	for (int32_t v = 0; v < 3; ++v)
	{
		const sid_voice_view vv = decode_voice(&s->text_state, v);
		char vname[32];
		char vval[64];
		snprintf(vname, sizeof vname, "SID Voice %" PRId32, v + 1);
		snprintf(vval, sizeof vval, "FREQ %" PRIu16 ", ENV %" PRIu8, vv.frequency, vv.envelope);

		const uint32_t vparent = next_idx;
		ui_access_node vn;
		memset(&vn, 0, sizeof vn);
		vn.key = next_key++;
		vn.name = dd_string_cstr(vname);
		vn.value = dd_string_cstr(vval);
		vn.bounds = rect_to_dips(l->voices[v], scale);
		vn.role = UI_ROLE_GROUP;
		vn.parent = UINT32_MAX;
		(void)ui_reply_node(reply, &vn);
		next_idx++;

		if (!rect_empty(l->mute[v]))
		{
			ui_access_node mn;
			memset(&mn, 0, sizeof mn);
			mn.key = next_key++;
			mn.state = UI_STATE_CHECKABLE | (mix.muted[v] ? UI_STATE_CHECKED : 0u);
			mn.name = iw3_cs("Mute");
			mn.bounds = rect_to_dips(l->mute[v], scale);
			mn.role = UI_ROLE_TOGGLE_BUTTON;
			mn.parent = vparent;
			(void)ui_reply_node(reply, &mn);
			next_idx++;
		}
		if (!rect_empty(l->solo[v]))
		{
			ui_access_node sn;
			memset(&sn, 0, sizeof sn);
			sn.key = next_key++;
			sn.state = UI_STATE_CHECKABLE | (mix.solo == v ? UI_STATE_CHECKED : 0u);
			sn.name = iw3_cs("Solo");
			sn.bounds = rect_to_dips(l->solo[v], scale);
			sn.role = UI_ROLE_TOGGLE_BUTTON;
			sn.parent = vparent;
			(void)ui_reply_node(reply, &sn);
			next_idx++;
		}
	}

	return UI_ANSWERED;
}

void iw3_sid_monitor_tune_changed(iw3_sid_monitor_state* s, ui_view* view)
{
	if (s == NULL)
	{
		return;
	}
	s->layout_songs = -1;
	s->built_position = -1.0;
	if (view != NULL && s->canvas.control.row != 0)
	{
		s->canvas.updates += 1;
		ui_update(view, s->canvas.control.row);
	}
}
