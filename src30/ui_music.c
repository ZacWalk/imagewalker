// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Shared monitor palette, canvas drawing helpers, and the audio spectrum visualiser canvas.

#include "ui_music.h"

#include "app.h"
#include "app_command_ids.h"
#include "app_commands.h"
#include "model_display.h"

#include "libdesktop/text/utf.h"
#include "libdesktop/ui/snapshot.h"

#include <math.h>
#include <stdio.h>

void iw3_monitor_colors_resolve(const ui_theme* theme, iw3_monitor_colors* out)
{
	ui_theme resolved;
	if (theme != NULL)
	{
		ui_theme_resolve(theme, &resolved);
	}
	else
	{
		ui_theme_defaults(true, &resolved);
	}

	const draw_color ground = ui_color_draw(resolved.ground);
	const draw_color text = ui_color_draw(resolved.text);
	const draw_color accent = resolved.selection != 0 ? ui_color_draw(resolved.selection)
	                                                  : ui_color_draw(resolved.accent);
	const float ground_lum = 0.2126f * ground.r + 0.7152f * ground.g + 0.0722f * ground.b;
	const bool is_light = ground_lum > 0.5f;

	out->is_light = is_light;
	out->panel = ui_color_draw(resolved.panel);
	out->text = text;
	out->text_muted = draw_color_lerp(text, ground, 0.35f);
	out->text_faint = draw_color_lerp(text, ground, 0.60f);
	out->on_badge = draw_color_rgba8(255u, 255u, 255u, 255u);
	out->accent = accent;
	out->accent_light = is_light ? draw_color_darken(accent, 0.18f) : draw_color_lerp(accent, text, 0.40f);
	out->information = ui_color_draw(resolved.info);
	out->green = ui_color_draw(resolved.success);
	out->orange = ui_color_draw(resolved.warning);
	out->red = ui_color_draw(resolved.error);
	out->raised = is_light ? IW3_MONITOR_RAISED_LIGHT : IW3_MONITOR_RAISED;
	out->line = is_light ? IW3_MONITOR_LINE_LIGHT : IW3_MONITOR_LINE;
}

static draw_font make_resolved_font(draw_text_cache* cache, const char* families, float size_px, int32_t weight,
                                    bool exact_size)
{
	if (cache == NULL)
	{
		return 0;
	}

	char resolved_buf[256];
	size_t resolved_len = 0;
	dd_string family = iw3_cs(families);
	if (draw_font_family_resolve(cache, family, dd_slice_u8_make((uint8_t*)resolved_buf, sizeof resolved_buf),
	                             &resolved_len) == DD_OK &&
	    resolved_len > 0)
	{
		family = dd_string_make((const uint8_t*)resolved_buf, resolved_len);
	}

	draw_font_desc desc;
	memset(&desc, 0, sizeof desc);
	desc.family = family;
	desc.size = size_px > 1.0f ? size_px : 1.0f;
	desc.weight = weight;
	desc.exact_size = exact_size;

	draw_font font = 0;
	if (draw_font_make(cache, &desc, &font) != DD_OK)
	{
		return 0;
	}
	return font;
}

draw_font iw3_monitor_font_dialog(draw_text_cache* cache, float scale)
{
	const float s = scale > 0.0f ? scale : 1.0f;
	return make_resolved_font(cache, "Segoe UI, sans-serif", 13.0f * s, 400, false);
}

draw_font iw3_monitor_font_title(draw_text_cache* cache, float scale)
{
	const float s = scale > 0.0f ? scale : 1.0f;
	return make_resolved_font(cache, "Segoe UI, sans-serif", 16.0f * s, 600, false);
}

draw_font iw3_monitor_font_code(draw_text_cache* cache, float scale)
{
	const float s = scale > 0.0f ? scale : 1.0f;
	return make_resolved_font(cache, "Cascadia Mono, Consolas, monospace", 12.5f * s, 400, true);
}

draw_font iw3_monitor_font_icon(draw_text_cache* cache, float scale)
{
	const float s = scale > 0.0f ? scale : 1.0f;
	return make_resolved_font(cache, "FluentSystemIcons-Resizable, Segoe Fluent Icons, Segoe UI Symbol", 16.0f * s, 400,
	                          false);
}

ld_size iw3_monitor_measure_text(draw_text_cache* cache, draw_font font, draw_text_style style, dd_string text,
                                 int32_t width_limit)
{
	ld_size out = {0, 0};
	if (cache == NULL || font == 0 || text.len == 0)
	{
		return out;
	}
	(void)draw_text_measure(cache, font, style, text, width_limit, 0, &out);
	return out;
}

int32_t iw3_monitor_line_height(draw_text_cache* cache, draw_font font)
{
	draw_font_info info;
	memset(&info, 0, sizeof info);
	if (cache == NULL || font == 0)
	{
		return 16;
	}
	if (draw_font_metrics(cache, font, &info) != DD_OK || info.height <= 0)
	{
		return 16;
	}
	return info.height;
}

void iw3_monitor_draw_panel(const ui_paint_event* p, ld_rect bounds, const iw3_monitor_colors* colors, float alpha)
{
	if (p == NULL || p->rec == NULL || colors == NULL)
	{
		return;
	}
	const int32_t radius = iw3_px(4.0, (double)p->scale);
	draw_list_fill_rounded_rect(p->rec, bounds, radius, draw_color_with_alpha(colors->panel, colors->panel.a * alpha));
}

void iw3_monitor_draw_text(const ui_paint_event* p, draw_font font, draw_text_style style, dd_string text,
                           ld_rect bounds, draw_color colour, draw_highlight_view highlights)
{
	if (p == NULL || p->rec == NULL || p->text == NULL || p->scratch == NULL || font == 0 || text.len == 0)
	{
		return;
	}
	const int32_t w = bounds.right - bounds.left;
	const int32_t h = bounds.bottom - bounds.top;
	if (w <= 0 || h <= 0)
	{
		return;
	}

	const draw_text_layout* layout = NULL;
	if (draw_text_layout_build(p->text, p->scratch, font, style, text, w, h, &layout) != DD_OK || layout == NULL)
	{
		return;
	}

	const ld_point origin = {bounds.left, bounds.top};
	draw_list_text(p->rec, layout, origin, colour, highlights);
}

void iw3_monitor_draw_icon(const ui_paint_event* p, draw_font icon_font, uint32_t icon_codepoint, ld_rect bounds,
                           draw_color colour)
{
	if (icon_codepoint == 0 || icon_font == 0)
	{
		return;
	}
	uint8_t utf8[8];
	const size_t n = txt_utf8_encode(icon_codepoint, dd_slice_u8_make(utf8, sizeof utf8));
	if (n == 0)
	{
		return;
	}
	const draw_highlight_view empty_hl = {NULL, 0};
	iw3_monitor_draw_text(p, icon_font, DRAW_TEXT_SINGLE_LINE_CENTRE, dd_string_make(utf8, n), bounds, colour,
	                      empty_hl);
}

/* ---- Music visualiser canvas --------------------------------------------------------------------------------- */

ld_rect iw3_music_visualizer_band(ld_rect bounds)
{
	const int32_t w = iw3_max_i32(0, bounds.right - bounds.left);
	const int32_t h = iw3_max_i32(0, bounds.bottom - bounds.top);
	const int32_t available_w = w - 2 * (w / 16);
	const int32_t available_h = h - 2 * (h / 16);
	/* Four pixels per stereo pair at 1x. Only shrink below 1x for a tiny preview. */
	const int32_t unit = iw3_min_i32(6, iw3_min_i32(available_w / 128, available_h / 48));
	const int32_t width = unit > 0 ? 128 * unit : iw3_min_i32(128, available_w);
	const int32_t height = unit > 0 ? 48 * unit : iw3_min_i32(48, available_h);
	const int32_t x = bounds.left + (w - width) / 2;
	const int32_t y = bounds.top + (h - height) / 2;
	return (ld_rect){x, y, x + width, y + height};
}

float iw3_music_visualizer_level(int32_t peak, int32_t bar)
{
	/* A full-scale sine peaks at 500 after the Hann window. Stay nearly linear near silence. */
	const float gain = 1.0f + (float)bar / (2.0f * IW3_AV_VISUALIZER_BAR_COUNT);
	return fminf(1.0f, log1pf((float)iw3_clamp_i32(peak, 0, 1000) * gain / 32.0f) / log1pf(500.0f / 32.0f));
}

void iw3_music_visualizer_paint(const iw3_av_visualizer_frame* frame, const ui_paint_event* p, bool fullscreen)
{
	if (p == NULL || p->rec == NULL)
	{
		return;
	}

	iw3_monitor_colors colors;
	iw3_monitor_colors_resolve(iw3_ui_app() != NULL ? iw3_ui_app()->theme : NULL, &colors);

	const float scale = p->scale > 0.0f ? p->scale : 1.0f;
	const int32_t pad = iw3_px((double)IW3_MONITOR_PANEL_PADDING, (double)scale);
	const ld_rect inner = iw3_music_visualizer_band(ld_rect_inflate(p->pixels, (ld_size){-pad, -pad}));
	if (inner.right <= inner.left || inner.bottom <= inner.top)
	{
		return;
	}

	const ld_rect panel = fullscreen ? ld_rect_inflate(inner, (ld_size){pad, pad}) : p->pixels;
	iw3_monitor_draw_panel(p, panel, &colors, 1.0f);
	draw_list_clip_push(p->rec, panel);

	/* Resting centre line so a paused file's panel is not empty. */
	const int32_t middle = (inner.top + inner.bottom) / 2;
	const int32_t line_h = iw3_px(1.0, (double)scale);
	const ld_rect rest_line = {inner.left, middle, inner.right, middle + line_h};
	draw_list_fill_rect(p->rec, rest_line, draw_color_with_alpha(colors.text, 0.12f));

	/* 32-bar stereo spectrum matching AudioScope. */
	if (frame != NULL)
	{
		const int32_t band_w = inner.right - inner.left;
		const int32_t half_h = (inner.bottom - inner.top - line_h) / 2;

		if (band_w >= IW3_AV_VISUALIZER_BAR_COUNT && half_h > 0)
		{
			const int32_t count = IW3_AV_VISUALIZER_BAR_COUNT;
			const int32_t gap = band_w >= count * 2 ? iw3_max_i32(1, band_w / (count * 4)) : 0;
			const int32_t total_gap = gap * (count - 1);
			const int32_t bar_w = iw3_max_i32(1, (band_w - total_gap) / count);
			const int32_t used_w = bar_w * count + total_gap;
			const int32_t start_x = inner.left + (band_w - used_w) / 2;
			const int32_t radius = iw3_max_i32(1, iw3_min_i32(bar_w / 3, iw3_px(2.0, (double)scale)));

			for (int32_t i = 0; i < count; ++i)
			{
				const int32_t x = start_x + i * (bar_w + gap);
				const float lv = iw3_music_visualizer_level(frame->data[0][i], i);
				const float rv = iw3_music_visualizer_level(frame->data[1][i], i);
				const int32_t lh = (int32_t)lroundf(lv * (float)half_h);
				const int32_t rh = (int32_t)lroundf(rv * (float)half_h);
				if (lh == 0 && rh == 0)
				{
					continue;
				}
				const float energy = lv + rv;
				const float phase = (0.25f + (float)i * 0.003f + energy * 0.04f) * 12.5663706f;
				const float red = 0.5f + 0.5f * cosf(phase);
				const draw_color ink = {red, 0.5f + 0.5f * sinf(phase), 1.0f - red,
				                        fminf(1.0f, fmaxf(0.4f, 0.25f + energy * 0.5f))};

				ui_canvas_part(p, (uint64_t)i + 1, (ld_rect){x, middle - lh, x + bar_w, middle + line_h + rh});
				if (lh > 0)
				{
					const ld_rect top_bar = {x, middle - lh, x + bar_w, middle};
					draw_list_fill_rounded_rect(p->rec, top_bar, radius, ink);
				}
				if (rh > 0)
				{
					const ld_rect bot_bar = {x, middle + line_h, x + bar_w, middle + line_h + rh};
					draw_list_fill_rounded_rect(p->rec, bot_bar, radius, ink);
				}
			}
		}
	}

	ui_canvas_part(p, 0, (ld_rect){0});
	draw_list_clip_pop(p->rec);
}

uint32_t iw3_music_visualizer_pointer(const ui_input* in)
{
	if (in == NULL)
	{
		return UI_DEFAULT;
	}
	if (in->kind == (uint16_t)UI_IN_POINTER_UP && in->button == (uint16_t)UI_POINTER_LEFT)
	{
		iw3_frame_invoke(IW3_CMD_PLAY);
		return UI_DONE;
	}
	if (in->kind == (uint16_t)UI_IN_POINTER_DOWN && in->button == (uint16_t)UI_POINTER_LEFT)
	{
		return UI_DONE;
	}
	return UI_DEFAULT;
}

uint32_t iw3_music_visualizer_snapshot(const iw3_av_visualizer_frame* frame, ld_rectf bounds, ui_reply* reply)
{
	if (reply == NULL)
	{
		return UI_DEFAULT;
	}

	char val[128];
	int32_t peak = 0;
	if (frame != NULL)
	{
		for (int32_t i = 0; i < IW3_AV_VISUALIZER_BAR_COUNT; ++i)
		{
			if (frame->data[0][i] > peak)
			{
				peak = frame->data[0][i];
			}
			if (frame->data[1][i] > peak)
			{
				peak = frame->data[1][i];
			}
		}
	}
	snprintf(val, sizeof val, "32 bars, peak %" PRId32, peak);

	ui_access_node node;
	memset(&node, 0, sizeof node);
	node.key = 1;
	node.state = 0;
	node.name = iw3_cs("Audio spectrum");
	node.value = dd_string_cstr(val);
	node.bounds = (ld_rectf){0.0f, 0.0f, bounds.width, bounds.height};
	node.role = UI_ROLE_IMAGE;
	node.parent = UINT32_MAX;
	(void)ui_reply_node(reply, &node);
	return UI_ANSWERED;
}
